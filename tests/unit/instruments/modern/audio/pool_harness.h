/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

// The voice pool specs' reference: Solo renders one part alone through a chain's stages over f32, as a Mono bank
// does; Harness runs a pool beside a Solo per part and counts where they differ, and by how much.
// BlockOnly<S> hides a stage's step form, and Twin runs a fused pool beside its BlockOnly twin: the fused render's
// reference. bank_order_mix sums a pool's kept block as render_into promises to, and a mixing Twin holds render_into to
// it.

import deluge.instruments.modern.audio.pool;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>
import deluge.dsp.core;

namespace pool_harness {

using deluge::dsp::f32;

/// @brief The larger of @p worst and @p d, a NaN in either winning: `std::max(worst, NaN)` keeps worst, which would
/// let a bound pass a NaN.
[[nodiscard]] inline f32 worse(f32 worst, f32 d) {
	if (std::isnan(worst)) {
		return worst;
	}
	return (d <= worst) ? worst : d; // false for a NaN d
}

using deluge::instruments::modern::audio::pool::GainRamp;
using deluge::instruments::modern::audio::pool::NoteOn;

template <class Chain, std::size_t kBlock>
class Solo;

/// One part through @p Stages alone, over f32: each stage's coefficients and start state for its note, its block
/// values as the caller gives them, and the stages' hooks as the pool calls them.
template <class... Stages, std::size_t kBlock>
class Solo<std::tuple<Stages...>, kBlock> {
public:
	using Shared = std::tuple<typename Stages::Shared...>;
	using Settings = std::tuple<deluge::instruments::modern::audio::pool::settings_t<Stages>...>;
	using Blocks = std::tuple<typename Stages::template BlockT<f32>...>;

	/// A part alone, with @p line_bytes of line of its own for a chain with a line stage: it starts as slot 0, so its
	/// line stages find that line wherever the pool put the part.
	Solo(const Shared& shared, const Settings& settings, NoteOn on, std::size_t line_bytes = 0)
	    : shared_{shared}, lines_(line_bytes), scratch_(deluge::instruments::modern::audio::pool::kLineScratchFloats),
	      line_bytes_{line_bytes} {
		on.slot = 0;
		each([&]<std::size_t I, class S>() {
			std::get<I>(coefficients_) = deluge::instruments::modern::audio::pool::coefficients_for<S>(
			    std::get<I>(shared_), std::get<I>(settings), on);
			std::get<I>(state_) =
			    deluge::instruments::modern::audio::pool::start_for<S>(std::get<I>(shared_), std::get<I>(settings), on);
		});
	}
	/// A chain with no settings: Settings{}.
	Solo(const Shared& shared, const NoteOn& on) : Solo{shared, Settings{}, on} {}

	/// Every stage's release hook, @p at samples into the next block.
	void release(uint32_t at = 0) {
		each([&]<std::size_t I, class S>() {
			if constexpr (deluge::instruments::modern::audio::pool::has_release<S>) {
				S::release(std::get<I>(shared_), std::get<I>(coefficients_), std::get<I>(state_), at);
			}
		});
	}
	/// The Solo after an InPlace change to @p next: every stage carries on under it.
	[[nodiscard]] Solo switched(const Shared& next) const {
		Solo out = *this;
		out.shared_ = next;
		return out;
	}
	/// The Solo a crossing part becomes under @p next: each stage whose Shared changed started afresh for @p on (and
	/// released on sample @p release_at when it is given), the rest carried, rising 0 → 1 over @p samples.
	[[nodiscard]] Solo crossed(const Shared& next, const Settings& settings, const NoteOn& on, f32 samples,
	                           std::optional<uint32_t> release_at = std::nullopt) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		Solo out = *this;
		each([&]<std::size_t I, class S>() {
			if (std::get<I>(shared_) == std::get<I>(next)) {
				return;
			}
			std::get<I>(out.coefficients_) = deluge::instruments::modern::audio::pool::coefficients_for<S>(
			    std::get<I>(next), std::get<I>(settings), on);
			std::get<I>(out.state_) =
			    deluge::instruments::modern::audio::pool::start_for<S>(std::get<I>(next), std::get<I>(settings), on);
			if constexpr (deluge::instruments::modern::audio::pool::has_release<S>) {
				if (release_at) {
					S::release(std::get<I>(next), std::get<I>(out.coefficients_), std::get<I>(out.state_), *release_at);
				}
			}
		});
		out.shared_ = next;
		out.ramp_ = {.from = 0.f, .step = 1.f / samples, .start = 0.f};
		return out;
	}
	/// The old side of a crossing part: falling 1 → 0 over @p samples.
	[[nodiscard]] Solo crossing_out(f32 samples) const {
		Solo out = *this;
		out.ramp_ = GainRamp::falling(ramp_, samples, 0);
		return out;
	}
	/// A fade as the pool's: a gain ramp falling to 0 over @p samples from sample @p at of the next block.
	void fade(f32 samples, uint32_t at = 0) { ramp_ = GainRamp::falling(ramp_, samples, at); }
	/// Whether any stage says the part has finished sounding, as the pool asks.
	[[nodiscard]] bool finished() const {
		bool done = false;
		each([&]<std::size_t I, class S>() {
			if constexpr (deluge::instruments::modern::audio::pool::has_finished<S>) {
				done = done || S::finished(std::get<I>(state_));
			}
		});
		return done;
	}
	/// The gain ramp, as the pool's lane would hold it.
	[[nodiscard]] const GainRamp& ramp() const { return ramp_; }
	/// One block of @p length samples (kBlock by default), stage by stage, with @p blocks as the block values, times
	/// the gain ramp while it moves.
	[[nodiscard]] std::array<f32, kBlock> block(const Blocks& blocks, std::size_t length = kBlock) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		std::array<f32, kBlock> io{};
		each([&]<std::size_t I, class S>() {
			if constexpr (deluge::instruments::modern::audio::pool::has_lines<S>) {
				S::render_block(std::get<I>(shared_), std::get<I>(coefficients_), std::get<I>(blocks),
				                std::get<I>(state_), std::span<f32>{io}.first(length),
				                deluge::instruments::modern::audio::pool::Lines{
				                    .base = lines_.data(), .stride = line_bytes_, .scratch = scratch_.data()});
			}
			else {
				S::render_block(std::get<I>(shared_), std::get<I>(coefficients_), std::get<I>(blocks),
				                std::get<I>(state_), std::span<f32>{io}.first(length));
			}
		});
		if (ramp_.step != 0.f) {
			for (std::size_t i = 0; i < length; ++i) {
				io[i] = io[i] * GainRamp::gain(ramp_.from, ramp_.step, ramp_.start, static_cast<f32>(i));
			}
			ramp_ = ramp_.after(length);
		}
		return io;
	}

private:
	template <class F>
	static void each(const F& f) {
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			(f.template operator()<I, Stages>(), ...);
		}(std::index_sequence_for<Stages...>{});
	}

	Shared shared_;
	std::vector<std::byte> lines_; ///< The part's own line, for a chain with a line stage (a copy has its own).
	std::vector<f32> scratch_;     ///< Its line scratch, as a pool's.
	std::size_t line_bytes_ = 0;
	std::tuple<typename Stages::template CoefficientsT<f32>...> coefficients_{};
	std::tuple<typename Stages::template StateT<f32>...> state_{};
	GainRamp ramp_{};
};

/// A pool and a Solo per part side by side: each block, every live part's output against its Solo's. A Solo starts at
/// the block its part is first live, as the pool admits it; release() releases the live parts' Solos.
template <class Pool, std::size_t kBlock>
struct Harness {
	using Part = Pool::Part;
	using Controls = void (*)(const Part&, typename Pool::Blocks&);
	using Key = std::pair<typename Pool::VoiceId, uint32_t>;
	/// A hook sent before a voice's Solos started: its sample, and whether it is already the part's own.
	struct Pending {
		uint32_t at = 0;
		bool own = false;
	};

	Harness(const typename Pool::Shared& s, Controls c, f32 fade = 8.f) : shared{s}, controls{c}, fade_samples{fade} {
		pool.set_shared(shared);
		pool.set_fade_samples(fade_samples);
	}

	Pool pool;
	typename Pool::Shared shared;
	Controls controls;
	f32 fade_samples;                   ///< The pool's fade length.
	typename Pool::Settings settings{}; ///< What each part takes at its start.
	std::map<Key, Solo<typename Pool::Chain, kBlock>> solos;
	std::set<Key> faded;
	std::map<typename Pool::VoiceId, Pending> release_at; ///< Releases sent before a voice's Solos started.
	std::map<typename Pool::VoiceId, Pending> fade_at;    ///< Fades sent before a voice's Solos started.
	std::size_t mismatches = 0;                           ///< Samples whose bits differ from the Solo's.
	std::size_t compared = 0;                             ///< Samples compared.
	f32 worst = 0.f;                                      ///< The largest |pool − solo|.
	f32 peak = 0.f;                                       ///< The largest |solo|, the scale of a gain error.

	std::size_t line_bytes = 0;   ///< Each slot's line, for a chain with a line stage.
	std::vector<std::byte> lines; ///< The pool's lines, capacity × line_bytes.
	std::vector<f32> scratch;     ///< The pool's line scratch.
	/// Gives the pool @p bytes of line per slot and its scratch, and each Solo its own line.
	void use_lines(std::size_t bytes) {
		line_bytes = bytes;
		lines.assign(pool.capacity() * bytes, std::byte{0});
		scratch.assign(deluge::instruments::modern::audio::pool::kLineScratchFloats, 0.f);
		pool.set_lines({.base = lines.data(), .stride = bytes, .scratch = scratch.data()});
	}

	/// The settings the pool's parts and their Solos start with from now.
	void set_settings(const typename Pool::Settings& s) {
		settings = s;
		pool.set_settings(settings);
	}
	/// Releases @p voice at @p at: its Solos now, or a part not yet started when its Solo starts.
	void release(typename Pool::VoiceId voice, uint32_t at = 0) {
		pool.release(voice, at);
		bool seen = false;
		for (auto& [key, solo] : solos) {
			if (key.first == voice) {
				solo.release(at);
				seen = true;
			}
		}
		if (!seen) {
			release_at.try_emplace(voice, own_offset(voice, at));
		}
	}
	/// Fades @p voice at @p at, its Solos with it (follow_steals then leaves them), or a part not yet started when its
	/// Solo starts.
	void fade(typename Pool::VoiceId voice, uint32_t at = 0) {
		pool.fade(voice, at);
		bool seen = false;
		for (auto& [key, solo] : solos) {
			if (key.first == voice) {
				seen = true;
				if (faded.insert(key).second) {
					solo.fade(fade_samples, at);
				}
			}
		}
		if (!seen) {
			fade_at.try_emplace(voice, own_offset(voice, at));
		}
	}
	/// A hook's sample @p at for @p voice before its Solo starts: its own, counted from where it starts, when it is
	/// live and waiting to run ahead (its `entry` is in this block's frame); else @p at, made its own when its Solo
	/// starts.
	[[nodiscard]] Pending own_offset(typename Pool::VoiceId voice, uint32_t at) const {
		Pending p{.at = at, .own = false};
		pool.for_each_part([&](std::size_t /*slot*/, const Part& part) {
			if (part.voice == voice && part.entering) {
				p = {.at = at > part.entry ? at - part.entry : 0U, .own = true};
			}
		});
		return p;
	}
	/// Fades the Solos of the parts the pool marked leaving since the last block.
	void follow_steals() {
		pool.for_each_part([&](std::size_t /*slot*/, const Part& part) {
			if (part.leaving && !part.faded) {
				auto entry = solos.find({part.voice, part.on.unison_part});
				if (entry != solos.end() && faded.insert(entry->first).second) {
					entry->second.fade(fade_samples);
				}
			}
		});
	}
	/// One block of the pool and every started part's Solo. A part noted on at sample k starts its Solo then, with the
	/// hooks sent before it started (at their samples less k): its first block is n − k samples, which the pool keeps
	/// no block of, so comparing starts with the next.
	void block() {
		follow_steals();
		pool.render(kBlock, controls);
		pool.for_each_part([&](std::size_t slot, const Part& part) {
			if (part.entering) {
				return; // not started
			}
			const Key key{part.voice, part.on.unison_part};
			auto [entry, fresh] = solos.try_emplace(key, shared, settings, part.on, line_bytes);
			const uint32_t k = part.on.offset;
			const auto own = [k](Pending p) { return p.own ? p.at : (p.at > k ? p.at - k : 0U); };
			if (fresh) {
				if (const auto r = release_at.find(part.voice); r != release_at.end()) {
					entry->second.release(own(r->second));
				}
				if (const auto f = fade_at.find(part.voice); f != fade_at.end() && faded.insert(key).second) {
					entry->second.fade(fade_samples, own(f->second));
				}
			}
			typename Pool::Blocks blocks{};
			controls(part, blocks);
			if (part.at.width == deluge::instruments::modern::audio::pool::Width::None) {
				std::ignore = entry->second.block(blocks, kBlock - part.entry); // ran ahead from part.entry
				return;
			}
			const std::array<f32, kBlock> want = entry->second.block(blocks);
			for (std::size_t i = 0; i < kBlock; ++i) {
				const f32 got = pool.output(slot, i);
				++compared;
				if (got != want[i]) {
					++mismatches;
				}
				worst = worse(worst, std::fabs(got - want[i]));
				peak = std::max(peak, std::fabs(want[i]));
			}
		});
	}
};

/// A stage's SettingsT, declared again by a wrapper of it when it has one.
template <class S>
struct SettingsOf {};
template <deluge::instruments::modern::audio::pool::has_settings S>
struct SettingsOf<S> {
	using SettingsT = S::SettingsT;
};

/// @p S without its step form: the same stage rendered only a whole block at a time, the fused render's reference.
template <class S>
struct BlockOnly : SettingsOf<S> {
	using Shared = S::Shared;
	using Settings = deluge::instruments::modern::audio::pool::settings_t<S>;
	template <class V>
	using CoefficientsT = S::template CoefficientsT<V>;
	template <class V>
	using BlockT = S::template BlockT<V>;
	template <class V>
	using StateT = S::template StateT<V>;
	static CoefficientsT<f32> coefficients(const Shared& shared, const NoteOn& on)
	requires(!deluge::instruments::modern::audio::pool::has_settings<S>)
	{
		return S::coefficients(shared, on);
	}
	static StateT<f32> start(const Shared& shared, const NoteOn& on)
	requires(!deluge::instruments::modern::audio::pool::has_settings<S>)
	{
		return S::start(shared, on);
	}
	static CoefficientsT<f32> coefficients(const Shared& shared, const Settings& settings, const NoteOn& on)
	requires deluge::instruments::modern::audio::pool::has_settings<S>
	{
		return S::coefficients(shared, settings, on);
	}
	static StateT<f32> start(const Shared& shared, const Settings& settings, const NoteOn& on)
	requires deluge::instruments::modern::audio::pool::has_settings<S>
	{
		return S::start(shared, settings, on);
	}
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io) {
		S::render_block(shared, c, b, st, io);
	}
	static void release(const Shared& shared, const CoefficientsT<f32>& c, StateT<f32>& st, uint32_t at)
	requires deluge::instruments::modern::audio::pool::has_release<S>
	{
		S::release(shared, c, st, at);
	}
	static bool finished(const StateT<f32>& st)
	requires deluge::instruments::modern::audio::pool::has_finished<S>
	{
		return S::finished(st);
	}
};

/// A part's mix gains in the specs: different per note, so a wrong lane's gain shows.
inline deluge::instruments::modern::audio::pool::StereoGain test_gain(const NoteOn& on) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return {.left = 0.25f * on.note / 64.f, .right = 0.5f - (on.note / 512.f)};
}

/// Adds @p pool's last kept block into @p left and @p right as render_into promises to: bank by bank (Poly4 banks in
/// order, then the remainder), each bank's live lanes times test_gain summed in lane order, then added in. Not across a
/// crossing block: render_into mixes a crossing bank's old side and new side apart, render keeps their per-lane sum.
template <class P>
void bank_order_mix(const P& pool, std::size_t n, std::span<f32> left, std::span<f32> right) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	struct Placed {
		std::size_t bank;
		std::size_t lane;
		std::size_t slot;
		deluge::instruments::modern::audio::pool::StereoGain gain;
	};
	std::vector<Placed> placed;
	pool.for_each_part([&](std::size_t slot, const typename P::Part& part) {
		const std::size_t bank =
		    part.at.width == deluge::instruments::modern::audio::pool::Width::Poly4 ? part.at.bank : 1000;
		placed.push_back({bank, part.at.lane, slot, test_gain(part.on)});
	});
	std::sort(placed.begin(), placed.end(),
	          [](const Placed& x, const Placed& y) { return x.bank != y.bank ? x.bank < y.bank : x.lane < y.lane; });
	for (std::size_t i = 0; i < n; ++i) {
		for (std::size_t k = 0; k < placed.size();) {
			const std::size_t bank = placed[k].bank;
			f32 acc_l = pool.output(placed[k].slot, i) * placed[k].gain.left;
			f32 acc_r = pool.output(placed[k].slot, i) * placed[k].gain.right;
			for (++k; k < placed.size() && placed[k].bank == bank; ++k) {
				acc_l = acc_l + (pool.output(placed[k].slot, i) * placed[k].gain.left);
				acc_r = acc_r + (pool.output(placed[k].slot, i) * placed[k].gain.right);
			}
			left[i] += acc_l;
			right[i] += acc_r;
		}
	}
}

/// Two pools whose chains have the same types, @p A fused and @p B stage by stage (its stages wrapped in BlockOnly),
/// fed alike through `pool` (note_on, release, for_each_part as the Harness's pool) and compared slot for slot each
/// block: the fused render's reference. With `mix` set, A renders into stereo and B (the same chain) to its banks,
/// and A's mix is held to bank_order_mix of B's blocks instead.
template <class A, class B, std::size_t kBlock, class Controls>
struct Twin {
	/// Both pools, driven as one.
	struct Both {
		std::unique_ptr<A> a = std::make_unique<A>();
		std::unique_ptr<B> b = std::make_unique<B>();
		std::size_t layout_differs = 0; ///< Notes given different voices, or blocks with different live counts.
		typename A::VoiceId note_on(NoteOn on, uint32_t order) {
			const auto va = a->note_on(on, order);
			layout_differs += va != b->note_on(on, order) ? 1 : 0;
			return va;
		}
		void release(typename A::VoiceId voice, uint32_t at = 0) {
			a->release(voice, at);
			b->release(voice, at);
		}
		void fade(typename A::VoiceId voice, uint32_t at = 0) {
			a->fade(voice, at);
			b->fade(voice, at);
		}
		template <class F>
		void for_each_part(const F& f) const {
			a->for_each_part(f);
		}
		[[nodiscard]] std::size_t live_parts() const { return a->live_parts(); }
	};
	Twin(const typename A::Shared& shared, Controls c, std::size_t n = kBlock) : controls{c}, block_length{n} {
		pool.a->set_shared(shared);
		pool.b->set_shared(shared);
	}
	/// Both pools' Shared from the next block.
	void set_shared(const typename A::Shared& shared, deluge::instruments::modern::audio::pool::Change change =
	                                                      deluge::instruments::modern::audio::pool::Change::Crossfade) {
		pool.a->set_shared(shared, change);
		pool.b->set_shared(shared, change);
	}
	/// Both pools' settings.
	void set_settings(const typename A::Settings& settings) {
		pool.a->set_settings(settings);
		pool.b->set_settings(settings);
	}
	Both pool;
	Controls controls;
	std::size_t block_length;
	std::size_t compared = 0;  ///< Samples compared.
	std::size_t differing = 0; ///< Samples whose bits differ.
	f32 worst = 0.f;           ///< The largest |A − B| of a sample compared.
	bool mix = false;          ///< Compare A's render_into against B's render, bank-order summed.
	bool mix_both = false;     ///< Compare A's render_into against B's: parts running ahead included.
	f32 gain_scale = 1.f;      ///< mix_both's gains are test_gain times this: a spec moves it to make them glide.
	void release(typename A::VoiceId voice, uint32_t at = 0) { pool.release(voice, at); }
	void block() {
		if (mix) {
			mix_block();
			return;
		}
		if (mix_both) {
			mix_both_block();
			return;
		}
		pool.a->render(block_length, controls);
		pool.b->render(block_length, controls);
		pool.layout_differs += pool.a->live_parts() != pool.b->live_parts() ? 1 : 0;
		pool.a->for_each_part([&](std::size_t slot, const typename A::Part& part) {
			if (part.at.width == deluge::instruments::modern::audio::pool::Width::None) {
				return; // not placed: it keeps no block (mix_both compares a part running ahead)
			}
			for (std::size_t i = 0; i < block_length; ++i) {
				++compared;
				const f32 a = pool.a->output(slot, i);
				const f32 b = pool.b->output(slot, i);
				differing += a != b ? 1 : 0;
				worst = worse(worst, std::fabs(a - b));
			}
		});
	}
	void mix_both_block() {
		std::vector<f32> a_l(block_length, 0.f);
		std::vector<f32> a_r(block_length, 0.f);
		std::vector<f32> b_l(block_length, 0.f);
		std::vector<f32> b_r(block_length, 0.f);
		const auto gain = [this](const auto& part) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			const deluge::instruments::modern::audio::pool::StereoGain g = test_gain(part.on);
			return deluge::instruments::modern::audio::pool::StereoGain{.left = g.left * gain_scale,
			                                                            .right = g.right * gain_scale};
		};
		pool.a->render_into(block_length, controls, gain, a_l, a_r);
		pool.b->render_into(block_length, controls, gain, b_l, b_r);
		pool.layout_differs += pool.a->live_parts() != pool.b->live_parts() ? 1 : 0;
		for (std::size_t i = 0; i < block_length; ++i) {
			++compared;
			differing += (a_l[i] != b_l[i] || a_r[i] != b_r[i]) ? 1 : 0;
			worst = worse(worse(worst, std::fabs(a_l[i] - b_l[i])), std::fabs(a_r[i] - b_r[i]));
		}
	}
	void mix_block() {
		std::vector<f32> got_l(block_length, 0.f);
		std::vector<f32> got_r(block_length, 0.f);
		std::vector<f32> want_l(block_length, 0.f);
		std::vector<f32> want_r(block_length, 0.f);
		pool.a->render_into(block_length, controls, [](const auto& part) { return test_gain(part.on); }, got_l, got_r);
		pool.b->render(block_length, controls);
		pool.layout_differs += pool.a->live_parts() != pool.b->live_parts() ? 1 : 0;
		bank_order_mix(*pool.b, block_length, want_l, want_r);
		for (std::size_t i = 0; i < block_length; ++i) {
			++compared;
			differing += (got_l[i] != want_l[i] || got_r[i] != want_r[i]) ? 1 : 0;
		}
	}
};

} // namespace pool_harness
