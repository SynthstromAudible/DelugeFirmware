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

export module deluge.instruments.modern.audio.pool:voice_pool;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.vector;
import :bank_shapes;
import :stage;

using namespace deluge::site::literals;

/// @file
/// @brief audio::pool::VoicePool: a float sound's voice parts in packed lane banks, shaped from the live part count.
export namespace deluge::instruments::modern::audio::pool {

/// @brief A part's gains into a stereo mix (VoicePool::render_into).
struct StereoGain {
	dsp::f32 left = 1.f;  ///< Into the left channel.
	dsp::f32 right = 1.f; ///< Into the right channel.
};

/// @brief @p v itself: one lane's sum.
[[nodiscard, gnu::always_inline]] inline dsp::f32 sum_lanes(dsp::f32 v) {
	return v;
}
/// @brief The lanes of @p v added in lane order: ((l0 + l1) + l2) + l3.
template <std::size_t N>
[[nodiscard, gnu::always_inline]] inline dsp::f32 sum_lanes(const dsp::Pack<dsp::f32, N>& v) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	dsp::f32 sum = v.get(0);
	for (std::size_t k = 1; k < N; ++k) {
		sum = sum + v.get(k);
	}
	return sum;
}

/// @brief A lane's gain over a block: `clamp(from + step · max(i − start, 0), 0, 1)` at sample i. The pool fades a
/// part by one (falling from where it starts) and crossfades by them; a lane that is not ramping has step 0, gain 1.
struct GainRamp {
	dsp::f32 from = 1.f;  ///< The gain at the block's start.
	dsp::f32 step = 0.f;  ///< Per sample from `start`: negative falling, positive rising, 0 still.
	dsp::f32 start = 0.f; ///< The sample it starts moving on.

	/// @brief The gain at sample @p i of lanes over @p V.
	template <class V>
	[[nodiscard, gnu::always_inline]] static V gain(const V& from, const V& step, const V& start, const V& i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::max;
		using dsp::min;
		return min(max(from + (step * max(i - start, V{0.f})), V{0.f}), V{1.f});
	}
	/// @brief The gain at sample @p i.
	[[nodiscard]] constexpr dsp::f32 at(dsp::f32 i) const { return gain(from, step, start, i); }
	/// @brief The ramp the next block continues after @p n samples of this one: its gain there, from there. A ramp
	/// within kSnap of its end has ended (1/n · n need not round to 1): a rising one stops at 1, a falling one stays at
	/// 0.
	[[nodiscard]] constexpr GainRamp after(std::size_t n) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto samples = static_cast<dsp::f32>(n);
		GainRamp next{.from = at(samples), .step = step, .start = start > samples ? start - samples : 0.f};
		if (next.step > 0.f && next.from >= 1.f - kSnap) {
			next = {};
		}
		else if (next.step < 0.f && next.from <= kSnap) {
			next.from = 0.f;
		}
		return next;
	}
	/// @brief How near its end a ramp has ended: far below a step of any fade, far above a rounding error.
	static constexpr dsp::f32 kSnap = 0x1p-16f;
	/// @brief Whether it has fallen to 0, to stay.
	[[nodiscard]] constexpr bool ended() const { return step < 0.f && from <= 0.f; }
	/// @brief A fall to 0 over @p samples from sample @p at, from where @p now is there.
	[[nodiscard]] static constexpr GainRamp falling(const GainRamp& now, dsp::f32 samples, uint32_t at) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto start = static_cast<dsp::f32>(at);
		return {.from = now.at(start), .step = -1.f / samples, .start = start};
	}
};

/// @brief No per-lane state of the pool's owner: what a pool holds beside its stages when its owner keeps none.
template <class V>
struct NoPartState {
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{};
};

template <class Chain, std::size_t kMaxBlock = 128, template <class> class PartStateT = NoPartState,
          LookAhead kLook = LookAhead::ByChain>
class VoicePool;

/// @brief A float sound's voice parts: one mono lane each, in Poly4 banks plus one remainder bank.
/// @details **Tiers.** note_on, release and cull edit the pool between renders, under the host's exclusion; render is
/// their only reader. **Block edge.** render first retires the parts that finished or whose fade ended, admits the
/// parts noted on since, lays the banks out for the live count (moving lanes only when the shapes change, counted by
/// moved_lanes()), writes every live part's block controls, then renders each live bank (a part noted on at a later
/// sample of the block runs ahead after the banks, alone, from that sample, and is placed at the next edge): the stages
/// before kFusedFrom a whole block each, then the steppable rest fused, one sample at a time through every stage
/// (render keeps each bank's block for output(); render_into adds it into a stereo mix as it goes, and never stores
/// it).
/// **Fades.** A stolen, culled or choked part fades by its lane's gain ramp (GainRamp), falling to 0 over the pool's
/// fade length from its sample, applied as its bank's block leaves it (only in a bank with a lane ramping), and retires
/// at the edge after its ramp ends.
/// **Polyphony** is given at construction with the storage that holds the Poly4 banks and the parts' records
/// (storage_bytes(polyphony) bytes, aligned to kStorageAlign); the pool never allocates or frees it, so its owner sizes
/// each pool and places it. It holds polyphony + kFadeSlots parts: a note steals while the parts that will sound
/// exceed the polyphony, and the stolen part fades in a slot of its own. A pool is neither copied nor moved: its spans
/// point into its storage.
/// @tparam Stages The chain, first stage the generator.
/// @tparam kMaxBlock The longest block, in samples.
/// @tparam PartStateT The owner's own state of a part, over V (its members V, U32Of<V>, arrays of them or structs with
/// `fields`, and its own `fields`): packed in each bank beside the stages' states and moved with its part wherever the
/// pool moves it; a new part's starts value-initialised.
/// @tparam kLook Whether a Mono bank's fused tail steps four samples at a time in closed form where its steppers can
/// (look_ahead_stepper): by the chain's kChainLooksAhead, or forced. **Look-ahead** holds a Mono bank to 2^-17 of the
/// exact render, not bit for bit (dsp_component_architecture.md, rule 4). Per piece, the tail's stages before the
/// first of its trailing look-ahead steppers step exactly into the bank's buffer, then the rest go four samples a
/// step, then the piece's last m mod 4 samples step exactly from where the groups left them.
template <pool_stage... Stages, std::size_t kMaxBlock, template <class> class PartStateT, LookAhead kLook>
// NOLINTNEXTLINE(bugprone-tagged-union-member-count): scratch_ is no tagged union: the bank it copies names its member
class VoicePool<std::tuple<Stages...>, kMaxBlock, PartStateT, kLook> {
public:
	using VoiceId = uint32_t;                                                 ///< A note's voice.
	using Shared = std::tuple<typename Stages::Shared...>;                    ///< The sound's code paths, per stage.
	using Settings = std::tuple<settings_t<Stages>...>;                       ///< What a part takes at its start.
	using Blocks = std::tuple<typename Stages::template BlockT<dsp::f32>...>; ///< One part's block controls.
	/// @brief A bank's block controls, over V.
	template <class V>
	using BlocksT = std::tuple<typename Stages::template BlockT<V>...>;
	/// @brief The owner's state of a bank's parts, over V.
	template <class V>
	using PartState = PartStateT<V>;
	using Chain = std::tuple<Stages...>; ///< The stages, in order.

	/// @brief The first stage of the steppable tail: every stage from it on steps, and a bank runs them fused, one
	/// sample at a time; the stages before it render a whole block each. sizeof...(Stages) when the last stage does
	/// not step.
	static constexpr std::size_t kFusedFrom = [] {
		constexpr std::array<bool, sizeof...(Stages)> kSteps{steppable_stage<Stages>...};
		std::size_t k = kSteps.size();
		while (k > 0 && kSteps[k - 1]) {
			--k;
		}
		return k;
	}();

	/// @brief Whether a Mono bank's fused tail looks ahead where its steppers can (kLook).
	static constexpr bool kLooksAhead =
	    kLook == LookAhead::On || (kLook == LookAhead::ByChain && kChainLooksAhead<std::tuple<Stages...>>);

	/// @brief Whether a stage keeps a line per part (has_lines): the pool then needs set_lines before a part renders.
	static constexpr bool kHasLines = (has_lines<Stages> || ...);
	/// @brief The stages a crossing render must give the same input and controls in its copy and its bank: every stage
	/// up to and including the last line stage (0 without one), since both renders step a line stage over the same
	/// line.
	static constexpr std::size_t kLineBound = [] {
		constexpr std::array<bool, sizeof...(Stages)> kLines{has_lines<Stages>...};
		std::size_t bound = 0;
		for (std::size_t k = 0; k < kLines.size(); ++k) {
			bound = kLines[k] ? k + 1 : bound;
		}
		return bound;
	}();
	static_assert(
	    [] {
		    constexpr std::array<bool, sizeof...(Stages)> kLines{has_lines<Stages>...};
		    for (std::size_t k = kFusedFrom; k < kLines.size(); ++k) {
			    if (kLines[k]) {
				    return false;
			    }
		    }
		    return true;
	    }(),
	    "a line stage renders a whole block: it sits before the fused tail");

	/// @brief Where a part's lane is.
	struct Address {
		Width width = Width::None; ///< None while unplaced.
		uint8_t bank = 0;          ///< The Poly4 bank's index; 0 for Mono and Poly2.
		uint8_t lane = 0;          ///< The lane in the bank.
	};

	/// @brief One voice part.
	struct Part {
		NoteOn on{};           ///< What it started from.
		VoiceId voice = 0;     ///< Its voice.
		uint32_t order = 0;    ///< When its note started, across every sound (the steal order).
		bool released = false; ///< Its note is off.
		/// While it waits: the sample of the block its release lands on; once live, while release_due, its own sample.
		uint32_t release_at = 0;
		bool release_due = false; ///< Live, released since its lane last rendered: the release lands on release_at.
		bool choked = false;      ///< While it waits: faded after it starts, from choke_at.
		uint32_t choke_at = 0;    ///< That fade's sample.
		bool entering = false;    ///< Live but not started: it runs ahead from sample `entry` of the next block.
		uint32_t entry = 0;       ///< The sample it starts on, kept until it is placed.
		bool leaving = false;     ///< Stolen, culled or choked: it fades from its fade's sample, then retires.
		bool done_ahead = false;  ///< It finished sounding while it ran ahead: it retires at the next edge, unplaced.
		bool faded = false;       ///< Its fade's ramp has ended: it retires at the next edge.
		bool crossfading = false; ///< This block it crosses over from the Shared before an edit to the one after.
		Address at{};             ///< Its lane.
	};

	/// @return The bytes a pool of @p polyphony needs.
	[[nodiscard]] static constexpr std::size_t storage_bytes(std::size_t polyphony) {
		return layout_for(polyphony + kFadeSlots).end;
	}

	/// @brief An empty pool of @p polyphony over @p storage; @p costs are its chain's cycles per sample per bank
	/// width.
	/// @param storage At least storage_bytes(polyphony) bytes aligned to kStorageAlign, outliving the pool.
	VoicePool(std::span<std::byte> storage, std::size_t polyphony, CostTable costs = {})
	    : costs_{costs}, polyphony_{polyphony}, capacity_{polyphony + kFadeSlots} {
		deluge::contract::audit(polyphony >= 1);
		deluge::contract::audit(storage.size() >= storage_bytes(polyphony));
		deluge::contract::audit(reinterpret_cast<uintptr_t>(storage.data()) % kStorageAlign
		                        == 0); // NOLINT(*-reinterpret-cast)
		const std::size_t capacity = capacity_;
		const Layout l = layout_for(capacity);
		poly4_ = place<Poly4Bank>(storage, l.banks, poly4_banks_for(capacity));
		pending_ = place<Lane>(storage, l.pending, capacity);
		parts_ = place<Part>(storage, l.parts, capacity);
		waiting_ = place<Part>(storage, l.waiting, capacity);
		live_ = place<bool>(storage, l.live, capacity);
		moves_ = place<bool>(storage, l.moves, capacity);
		retired_ = place<VoiceId>(storage, l.retired, 3 * capacity);
		dropped_ = place<VoiceId>(storage, l.dropped, 2 * capacity);
		for (auto& bank : poly4_) {
			bank.part.fill(kEmpty);
		}
		poly2_.part.fill(kEmpty);
		mono_.part.fill(kEmpty);
		entry_.part.fill(kEmpty);
	}
	VoicePool(const VoicePool&) = delete;
	VoicePool& operator=(const VoicePool&) = delete;
	VoicePool(VoicePool&&) = delete;
	VoicePool& operator=(VoicePool&&) = delete;
	~VoicePool() = default;

	/// @return The most parts that sound, fading ones aside.
	[[nodiscard]] std::size_t polyphony() const { return polyphony_; }
	/// @return The most parts the pool holds: its polyphony and kFadeSlots fading.
	[[nodiscard]] std::size_t capacity() const { return capacity_; }
	/// @brief The chain's cycles per sample per bank width, for a sound whose costs changed.
	void set_costs(CostTable costs) { costs_ = costs; }

	/// @brief The sound's code-path choices for every stage, which every bank reads, from the next edge (the last
	/// call before it wins).
	/// @param change Crossfade (an edit): each held part that sounded crosses over the next block from the old Shared
	/// to this one, its changed stages started afresh; InPlace (a change the budget makes): every part switches.
	void set_shared(const Shared& shared, Change change = Change::Crossfade) {
		next_shared_ = shared;
		// An edit since the last edge still crosses over, whatever change follows it in the same block
		next_change_ = shared_due_ && next_change_ == Change::Crossfade ? Change::Crossfade : change;
		shared_due_ = true;
	}
	/// @brief A part's own settings, which a controls callable that takes a third argument may set each block: when
	/// `changed`, the part's stages with settings take `settings` before the block renders (an envelope from its stage
	/// and phase); with `release` too, their release hooks run again at once (a released part whose new program has a
	/// release of its own). The pool hands one scratch to every part, its flags cleared: `settings` holds what the last
	/// part set, so a callable that changes them sets them whole.
	struct PartSettings {
		Settings settings{};
		bool changed = false;
		bool release = false;
	};

	/// @brief The sound's settings: a part takes the settings in effect at the edge that admits it (a note waiting for
	/// that edge takes these); a held part keeps its own.
	void set_settings(const Settings& settings) { settings_ = settings; }
	/// @brief The slots' lines (capacity() regions of lines.stride bytes from lines.base), for a chain with a line
	/// stage. Set it outside the render; the pool never frees what it points at.
	void set_lines(Lines lines) { lines_ = lines; }
	/// @brief A fade's length in samples (the host's block): a fade started from now on falls to 0 over it.
	void set_fade_samples(dsp::f32 samples) {
		deluge::contract::audit(samples >= 1.f);
		fade_samples_ = samples;
	}

	/// @brief Starts a voice of @p on.unison_count parts, admitted at the next block edge.
	/// @param on The note; each part gets its own unison_part.
	/// @param order When the note started, across every sound.
	/// @return The voice, for release; 0 when the pool refuses the note: the voices it has dropped before they started,
	/// with those that may still be, would be more than it can name at the next edge (far more notes in one block
	/// than its polyphony).
	VoiceId note_on(NoteOn on, uint32_t order) {
		deluge::contract::audit((!kHasLines || lines_.base != nullptr),
		                        "a chain with a line stage needs set_lines before a note"_f);
		deluge::contract::audit(on.unison_count >= 1 && on.unison_count <= polyphony_);
		// Every voice that has not started may yet be dropped (stolen or faded), and each dropped one is named at the
		// next edge: they must all fit dropped_ (a voice has a part at least, so parts bound it)
		if (dropped_count_ + not_started_parts() + 1 > dropped_.size()) {
			return 0;
		}
		while (committed_parts() + on.unison_count > polyphony_) {
			if (steal_one() == 0) {
				break;
			}
		}
		const VoiceId voice = ++last_voice_;
		for (uint32_t u = 0; u < on.unison_count; ++u) {
			deluge::contract::audit(waiting_count_ < capacity_);
			NoteOn part_on = on;
			part_on.unison_part = u;
			waiting_[waiting_count_++] = Part{.on = part_on, .voice = voice, .order = order};
		}
		return voice;
	}

	/// @brief Renders one block of @p n samples. See the class description for the edge's steps.
	/// @param controls `controls(const Part&, Blocks&)`: fills a part's block controls; or `controls(const Part&,
	/// Blocks&, PartSettings&)`, which may also hand the part its own settings (PartSettings); or, a bank at a time,
	/// `controls(const std::array<const Part*, N>&, BlocksT<V>&, PartState<V>&, std::span<PartSettings, N>)` (a null
	/// part an empty lane, whose blocks it leaves; N and V the bank's: 4 and Pack<f32, 4> for a Poly4 bank, 1 and f32
	/// for a Mono bank or a part running ahead).
	template <class Controls>
	void render(std::size_t n, const Controls& controls) {
		deluge::contract::audit(n > 0 && n <= kMaxBlock);
		edge();
		for_each_live_bank([&](auto& bank) {
			render_live_bank(bank, n, controls, [](auto& b) { return ToBuffer<std::remove_cvref_t<decltype(b)>>{&b}; });
		});
		run_entries(n, controls, [](const Part& /*part*/) { return Discard{}; });
		end_block();
		if constexpr (deluge::contract::kAudit) {
			outputs_current_ = true;
		}
	}

	/// @brief Renders one block of @p n samples and adds every live part, times its gains, into @p left and @p right:
	/// each bank's lanes summed in lane order as it renders, bank after bank (Poly4 banks, then the remainder). A
	/// fused bank never stores its block, so output() does not read this block.
	/// @param controls As render's.
	/// @param gain `gain(const Part&) -> StereoGain`, called once per live part, or `gain(const std::array<const Part*,
	/// N>&, const PartState<V>&) -> std::array<StereoGain, N>`, once per bank (a null part an empty lane), after its
	/// bank's controls are written and before it renders. A part's gains glide across the block from last block's (its
	/// first block takes them at once). A bank crossing over from an old Shared adds its old render first, then its new
	/// one: render's kept block sums the two per lane before any mix, so in a crossing block the two differ by
	/// rounding.
	template <class Controls, class Gain>
	void render_into(std::size_t n, const Controls& controls, const Gain& gain, std::span<dsp::f32> left,
	                 std::span<dsp::f32> right) {
		deluge::contract::audit(n > 0 && n <= kMaxBlock && left.size() >= n && right.size() >= n);
		edge();
		for_each_live_bank([&](auto& bank) {
			render_live_bank(bank, n, controls, [&](auto& b) { return stereo_sink(b, n, gain, left, right); });
		});
		run_entries(n, controls, [&](const Part& part) {
			const StereoGain g = lane_gains(entry_, gain)[0];
			return ToStereo<dsp::f32>{.left_gain = g.left,
			                          .right_gain = g.right,
			                          .left = left.data() + part.entry,
			                          .right = right.data() + part.entry};
		});
		if constexpr (deluge::contract::kAudit) {
			// Only a chain with no fused tail keeps its block, and only while no lane ramped or crossed: the ramps and
			// the old side are applied as the block leaves for the mix.
			outputs_current_ = kFusedFrom == sizeof...(Stages) && !ramped_;
			ramped_ = false;
		}
		end_block();
	}

	/// @brief Releases @p voice's parts on sample @p at of the next block: each stage's release hook, at once for a
	/// live part, at admission for a waiting one.
	void release(VoiceId voice, uint32_t at = 0) {
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (live_[s] && parts_[s].voice == voice && !parts_[s].released) {
				parts_[s].released = true;
				const uint32_t lane_at = lane_offset(parts_[s], at);
				parts_[s].release_at = lane_at;
				parts_[s].release_due = true;
				releases_due_ = true;
				apply_to_state(s, [&](Lane& lane) { release_hooks(lane, lane_at); });
			}
		}
		for (std::size_t w = 0; w < waiting_count_; ++w) {
			if (waiting_[w].voice == voice) {
				waiting_[w].release_at = waiting_[w].released ? std::min(waiting_[w].release_at, at) : at;
				waiting_[w].released = true;
			}
		}
	}

	/// @brief Makes @p voice leave from sample @p at of the next block: its live parts fade and then retire; a part
	/// that would start at or after @p at never starts, one that starts before it sounds until then.
	void fade(VoiceId voice, uint32_t at = 0) { std::ignore = leave(voice, at); }

	/// @brief Makes at least @p parts parts leave: whole voices, released ones first, oldest first.
	void cull(std::size_t parts) {
		std::size_t gone = 0;
		while (gone < parts) {
			const std::size_t taken = steal_one();
			if (taken == 0) {
				break;
			}
			gone += taken;
		}
	}

	/// @return The parts that have not started: waiting, or live and still to run ahead.
	[[nodiscard]] std::size_t not_started_parts() const {
		std::size_t n = waiting_count_;
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (live_[s] && parts_[s].entering) {
				++n;
			}
		}
		return n;
	}

	/// @return The parts that need a slot: live and not leaving, plus waiting (a choked one too, until it starts).
	[[nodiscard]] std::size_t committed_parts() const {
		std::size_t n = waiting_count_;
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (live_[s] && !parts_[s].leaving) {
				++n;
			}
		}
		return n;
	}

	/// @return The parts whose notes are held: waiting or live, neither released nor leaving.
	[[nodiscard]] std::size_t held_parts() const {
		std::size_t n = 0;
		for (std::size_t w = 0; w < waiting_count_; ++w) {
			n += !waiting_[w].released && !waiting_[w].choked ? 1 : 0;
		}
		for (std::size_t s = 0; s < capacity_; ++s) {
			n += live_[s] && !parts_[s].released && !parts_[s].leaving ? 1 : 0;
		}
		return n;
	}

	/// @return The slot of @p part, a live part as the pool's callbacks are given it.
	[[nodiscard]] std::size_t slot_of(const Part& part) const {
		const auto slot = static_cast<std::size_t>(&part - parts_.data());
		deluge::contract::audit(slot < capacity_ && live_[slot]);
		return slot;
	}

	/// @brief Calls `f(slot, part)` for each live part.
	template <class F>
	void for_each_part(const F& f) const {
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (live_[s]) {
				f(s, parts_[s]);
			}
		}
	}

	/// @brief Sample @p i of the last block of the part in @p slot: the block render kept (render_into keeps none).
	[[nodiscard]] dsp::f32 output(std::size_t slot, std::size_t i) const {
		deluge::contract::audit(outputs_current_); // render_into does not keep a fused bank's block
		const Address at = parts_[slot].at;
		switch (at.width) {
		case Width::Poly4:
			return poly4_[at.bank].buffer[i].get(at.lane);
		case Width::Poly2:
			return poly2_.buffer[i].get(at.lane);
		case Width::Mono:
			return mono_.buffer[i];
		case Width::None:
			break;
		}
		return 0.f;
	}

	/// @return The voices gone at the last render's edge: those whose last part retired, and those dropped (stolen,
	/// faded) before they started.
	[[nodiscard]] std::span<const VoiceId> retired_voices() const { return retired_.first(retired_count_); }

	/// @return The banks the last render used.
	[[nodiscard]] Shapes shapes() const { return shapes_; }
	/// @return The live parts.
	[[nodiscard]] std::size_t live_parts() const { return live_count_; }
	/// @return The lanes moved between banks since the pool was made; a new part's first placement is not a move.
	[[nodiscard]] std::size_t moved_lanes() const { return moved_lanes_; }

	/// @return Cycles per sample of the banks the last render used.
	[[nodiscard]] dsp::f32 cost() const { return cost_of(shapes_, costs_); }
	/// @return What @p parts parts more than are committed would add, per sample.
	[[nodiscard]] dsp::f32 marginal_cost(std::size_t parts) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const std::size_t now = committed_parts();
		return cost_of(shapes_for(now + parts), costs_) - cost_of(shapes_for(now), costs_);
	}
	/// @return What @p parts parts fewer than are committed would save, per sample.
	[[nodiscard]] dsp::f32 saving(std::size_t parts) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const std::size_t now = committed_parts();
		return cost_of(shapes_for(now), costs_) - cost_of(shapes_for(now - std::min(parts, now)), costs_);
	}

private:
	static constexpr int16_t kEmpty = -1;
	static_assert(((!requires { &Stages::release; } || has_release<Stages>) && ...),
	              "a stage's release hook is release(shared, coefficients, state, at)");
	static_assert((!requires { &Stages::fade; } && ...), "the pool fades its parts itself: a stage has no fade hook");

	/// One lane's every stage part, as scalars: what a lane move copies.
	struct Lane {
		std::tuple<typename Stages::template CoefficientsT<dsp::f32>...> coefficients{};
		std::tuple<typename Stages::template BlockT<dsp::f32>...> block{};
		std::tuple<typename Stages::template StateT<dsp::f32>...> state{};
		GainRamp ramp{};
		dsp::f32 gain_left = 0.f; ///< Last block's mix gains (render_into), which the next block glides from.
		dsp::f32 gain_right = 0.f;
		dsp::f32 gain_known = 0.f; ///< 1 once a block has mixed it: its first takes its gains at once.
		[[no_unique_address]] PartStateT<dsp::f32> part_state{}; ///< The owner's state of the part.
	};

	/// A bank of kLanes lanes over V.
	template <class V, std::size_t kLanes>
	struct Bank {
		std::tuple<typename Stages::template CoefficientsT<V>...> coefficients{};
		std::tuple<typename Stages::template BlockT<V>...> block{};
		std::tuple<typename Stages::template StateT<V>...> state{};
		std::array<V, kMaxBlock> buffer{};
		V ramp_from{1.f}; ///< Each lane's GainRamp, packed.
		V ramp_step{0.f};
		V ramp_start{0.f};
		V gain_left{0.f}; ///< Each lane's last mix gains, and whether it has any.
		V gain_right{0.f};
		V gain_known{0.f};
		[[no_unique_address]] PartStateT<V> part_state{}; ///< The owner's state of each lane's part.
		std::array<int16_t, kLanes> part{};               ///< The slot in each lane, or kEmpty.
		bool ramping = false; ///< Whether a lane may be ramping: its block leaves through the ramps.
	};

	using Poly4Bank = Bank<dsp::Pack<dsp::f32, 4>, 4>;
	using Poly2Bank = Bank<dsp::Pack<dsp::f32, 2>, 2>;
	using MonoBank = Bank<dsp::f32, 1>;
	static_assert(std::is_trivially_destructible_v<Poly4Bank> && std::is_trivially_destructible_v<Lane>
	              && std::is_trivially_destructible_v<Part>);
	static_assert(std::is_trivially_destructible_v<Poly2Bank> && std::is_trivially_destructible_v<MonoBank>);

public:
	/// @brief The alignment a pool's storage needs.
	static constexpr std::size_t kStorageAlign = std::max({alignof(Poly4Bank), alignof(Lane), alignof(Part)});

private:
	/// The most Poly4 banks any part count up to @p capacity renders.
	[[nodiscard]] static constexpr std::size_t poly4_banks_for(std::size_t capacity) {
		std::size_t most = 0;
		for (std::size_t n = 0; n <= capacity; ++n) {
			most = std::max(most, shapes_for(n).poly4_banks());
		}
		return most;
	}
	/// Where each of a pool's spans starts in its storage, and where the storage ends.
	struct Layout {
		std::size_t banks = 0;
		std::size_t pending = 0;
		std::size_t parts = 0;
		std::size_t waiting = 0;
		std::size_t live = 0;
		std::size_t moves = 0;
		std::size_t retired = 0;
		std::size_t dropped = 0;
		std::size_t end = 0;
	};
	[[nodiscard]] static constexpr Layout layout_for(std::size_t capacity) {
		std::size_t at = 0;
		const auto take = [&](std::size_t align, std::size_t bytes) {
			at = (at + align - 1) / align * align;
			const std::size_t here = at;
			at += bytes;
			return here;
		};
		Layout l;
		l.banks = take(alignof(Poly4Bank), sizeof(Poly4Bank) * poly4_banks_for(capacity));
		l.pending = take(alignof(Lane), sizeof(Lane) * capacity);
		l.parts = take(alignof(Part), sizeof(Part) * capacity);
		l.waiting = take(alignof(Part), sizeof(Part) * capacity);
		l.live = take(alignof(bool), capacity);
		l.moves = take(alignof(bool), capacity);
		// An edge names the voices dropped before they started (waiting or not yet run ahead: up to twice capacity, as
		// note_on refuses a note that would drop more) and those whose parts finished (up to capacity).
		l.retired = take(alignof(VoiceId), sizeof(VoiceId) * 3 * capacity);
		l.dropped = take(alignof(VoiceId), sizeof(VoiceId) * 2 * capacity);
		l.end = at;
		return l;
	}
	/// @p n value-initialised Ts made at @p offset in @p storage.
	template <class T>
	[[nodiscard]] static std::span<T> place(std::span<std::byte> storage, std::size_t offset, std::size_t n) {
		T* first = nullptr;
		for (std::size_t k = 0; k < n; ++k) {
			// The storage is raw bytes the pool's owner gave it: each T is made in it here.
			T* made = std::construct_at(
			    reinterpret_cast<T*>(storage.data() + offset + (k * sizeof(T)))); // NOLINT(*-reinterpret-cast)
			if (k == 0) {
				first = made;
			}
		}
		return {first, n};
	}
	/// Lane @p lane of @p packed as a scalar (a plain copy for a Mono bank).
	template <class S, class P>
	[[nodiscard]] static S take(const P& packed, std::size_t lane) {
		if constexpr (std::same_as<P, S>) {
			deluge::contract::audit(lane == 0);
			return packed;
		}
		else if constexpr (std::same_as<S, dsp::f32>) {
			return packed.get(lane);
		}
		else {
			return dsp::get_lane<S>(packed, lane);
		}
	}

	template <class B>
	static void write_lane(B& bank, std::size_t lane, const Lane& from) {
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			(dsp::place_lane(std::get<I>(bank.coefficients), lane, std::get<I>(from.coefficients)), ...);
			(dsp::place_lane(std::get<I>(bank.block), lane, std::get<I>(from.block)), ...);
			(dsp::place_lane(std::get<I>(bank.state), lane, std::get<I>(from.state)), ...);
		}(std::index_sequence_for<Stages...>{});
		dsp::place_lane(bank.ramp_from, lane, from.ramp.from);
		dsp::place_lane(bank.ramp_step, lane, from.ramp.step);
		dsp::place_lane(bank.ramp_start, lane, from.ramp.start);
		bank.ramping = bank.ramping || from.ramp.step != 0.f;
		dsp::place_lane(bank.gain_left, lane, from.gain_left);
		dsp::place_lane(bank.gain_right, lane, from.gain_right);
		dsp::place_lane(bank.gain_known, lane, from.gain_known);
		dsp::place_lane(bank.part_state, lane, from.part_state);
	}
	template <class B>
	[[nodiscard]] static Lane read_lane(const B& bank, std::size_t lane) {
		Lane to;
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			((std::get<I>(to.coefficients) =
			      take<std::tuple_element_t<I, decltype(to.coefficients)>>(std::get<I>(bank.coefficients), lane)),
			 ...);
			((std::get<I>(to.block) = take<std::tuple_element_t<I, decltype(to.block)>>(std::get<I>(bank.block), lane)),
			 ...);
			((std::get<I>(to.state) = take<std::tuple_element_t<I, decltype(to.state)>>(std::get<I>(bank.state), lane)),
			 ...);
		}(std::index_sequence_for<Stages...>{});
		to.ramp = {.from = take<dsp::f32>(bank.ramp_from, lane),
		           .step = take<dsp::f32>(bank.ramp_step, lane),
		           .start = take<dsp::f32>(bank.ramp_start, lane)};
		to.gain_left = take<dsp::f32>(bank.gain_left, lane);
		to.gain_right = take<dsp::f32>(bank.gain_right, lane);
		to.gain_known = take<dsp::f32>(bank.gain_known, lane);
		to.part_state = take<PartStateT<dsp::f32>>(bank.part_state, lane);
		return to;
	}

	/// Calls `f(bank)` on the bank @p at names.
	template <class F>
	void with_bank(Address at, const F& f) {
		switch (at.width) {
		case Width::Poly4:
			f(poly4_[at.bank]);
			break;
		case Width::Poly2:
			f(poly2_);
			break;
		case Width::Mono:
			f(mono_);
			break;
		case Width::None:
			break;
		}
	}

	/// A started part's lane: every stage's coefficients and start state for its note.
	[[nodiscard]] Lane started(const Part& part) const {
		Lane lane;
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			((std::get<I>(lane.coefficients) =
			      coefficients_for<Stages>(std::get<I>(shared_), std::get<I>(settings_), part.on)),
			 ...);
			((std::get<I>(lane.state) = start_for<Stages>(std::get<I>(shared_), std::get<I>(settings_), part.on)), ...);
		}(std::index_sequence_for<Stages...>{});
		return lane;
	}

	/// Moves waiting parts into free slots, unplaced, with their started lanes held until layout places them.
	void admit() {
		std::size_t kept = 0;
		for (std::size_t w = 0; w < waiting_count_; ++w) {
			const std::size_t slot = free_slot();
			if (slot == capacity_) {
				// No slot until a fade retires: it starts at a later edge, a block late. A choked one would sound in
				// the wrong block: it is dropped.
				if (waiting_[w].choked) {
					const VoiceId voice = std::exchange(waiting_[w].voice, 0); // not itself "elsewhere"
					name_dropped(voice);
				}
				else {
					waiting_[kept++] = waiting_[w];
				}
				continue;
			}
			Part& part = parts_[slot];
			part = waiting_[w];
			part.on.slot = static_cast<uint32_t>(slot);
			part.at = {};
			part.entry = part.on.offset;
			part.entering = part.entry > 0;
			pending_[slot] = started(part);
			if (part.released) {
				part.release_at = lane_offset(part, part.release_at);
				part.release_due = true;
				releases_due_ = true;
				release_hooks(pending_[slot], part.release_at);
			}
			if (part.choked) {
				part.leaving = true;
				pending_[slot].ramp =
				    GainRamp::falling(pending_[slot].ramp, fade_samples_, lane_offset(part, part.choke_at));
			}
			live_[slot] = true;
			++live_count_;
		}
		waiting_count_ = kept;
	}

	[[nodiscard]] std::size_t free_slot() const {
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (!live_[s]) {
				return s;
			}
		}
		return capacity_;
	}

	/// Whether a lane at @p at survives into @p target.
	[[nodiscard]] static bool survives(Address at, Shapes target) {
		if (at.width == Width::Poly4) {
			return at.bank < target.poly4_banks();
		}
		return at.width != Width::None && at.width == target.remainder;
	}

	/// Vacates @p at: the lane gets the quiet value-initialised parts.
	void vacate(Address at) {
		with_bank(at, [&](auto& bank) {
			write_lane(bank, at.lane, Lane{});
			bank.part[at.lane] = kEmpty;
		});
	}

	/// The next free lane in @p target, in order: Poly4 banks, then the remainder bank.
	[[nodiscard]] Address free_lane(Shapes target) const {
		for (std::size_t b = 0; b < target.poly4_banks(); ++b) {
			for (std::size_t l = 0; l < 4; ++l) {
				if (poly4_[b].part[l] == kEmpty) {
					return {.width = Width::Poly4, .bank = static_cast<uint8_t>(b), .lane = static_cast<uint8_t>(l)};
				}
			}
		}
		if (target.remainder == Width::Poly2) {
			for (std::size_t l = 0; l < 2; ++l) {
				if (poly2_.part[l] == kEmpty) {
					return {.width = Width::Poly2, .lane = static_cast<uint8_t>(l)};
				}
			}
		}
		if (target.remainder == Width::Mono && mono_.part[0] == kEmpty) {
			return {.width = Width::Mono};
		}
		deluge::contract::audit(false, "the target shapes hold every live part"_f);
		return {};
	}

	/// Lays the banks out for the live count: parts in surviving banks stay, the rest move into free lanes, new parts
	/// are placed; a bank that is not rendered keeps no part. A moving lane waits in its slot's pending_, where a new
	/// part's started lane already is.
	void layout() {
		std::size_t placing = 0;
		for (std::size_t s = 0; s < capacity_; ++s) {
			placing += live_[s] && !parts_[s].entering ? 1 : 0;
		}
		const Shapes target = shapes_for(placing);
		std::ranges::fill(moves_, false);
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (!live_[s] || parts_[s].entering) {
				continue;
			}
			Part& part = parts_[s];
			if (part.at.width == Width::None) {
				moves_[s] = true;
			}
			else if (!survives(part.at, target)) {
				with_bank(part.at, [&](auto& bank) { pending_[s] = read_lane(bank, part.at.lane); });
				vacate(part.at);
				part.at = {};
				moves_[s] = true;
				++moved_lanes_;
			}
		}
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (!moves_[s]) {
				continue;
			}
			const Address at = free_lane(target);
			with_bank(at, [&](auto& bank) {
				write_lane(bank, at.lane, pending_[s]);
				bank.part[at.lane] = static_cast<int16_t>(s);
			});
			parts_[s].at = at;
			parts_[s].entry = 0;
		}
		shapes_ = target;
	}

	/// Runs @p f on the part in @p slot's lane as scalars, then writes it back.
	template <class F>
	void apply_to_state(std::size_t slot, const F& f) {
		const Address at = parts_[slot].at;
		if (at.width == Width::None) {
			f(pending_[slot]);
			return;
		}
		with_bank(at, [&](auto& bank) {
			Lane lane = read_lane(bank, at.lane);
			f(lane);
			write_lane(bank, at.lane, lane);
		});
	}

	/// Every stage's release hook on @p lane, @p at samples into the next block.
	void release_hooks(Lane& lane, uint32_t at) const {
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			(
			    [&] {
				    if constexpr (has_release<Stages>) {
					    Stages::release(std::get<I>(shared_), std::get<I>(lane.coefficients), std::get<I>(lane.state),
						                at);
				    }
			    }(),
			    ...);
		}(std::index_sequence_for<Stages...>{});
	}
	/// Whether any stage says the part in lane @p lane of @p bank has finished sounding; reads its states alone.
	template <class B>
	[[nodiscard]] static bool lane_finished(const B& bank, std::size_t lane) {
		bool done = false;
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			(
			    [&] {
				    if constexpr (has_finished<Stages>) {
					    done = done
					           || Stages::finished(
					               take<typename Stages::template StateT<dsp::f32>>(std::get<I>(bank.state), lane));
				    }
			    }(),
			    ...);
		}(std::index_sequence_for<Stages...>{});
		return done;
	}

	/// Marks one voice leaving (released voices first, then the oldest; waiting voices too, which never sounded) and
	/// fades its live parts. @return The parts it takes, 0 if none is left to take.
	std::size_t steal_one() {
		// A waiting part already choked costs nothing audible to drop
		for (std::size_t w = 0; w < waiting_count_; ++w) {
			if (waiting_[w].choked) {
				return leave(waiting_[w].voice);
			}
		}
		VoiceId victim = 0;
		bool victim_released = false;
		uint32_t victim_order = std::numeric_limits<uint32_t>::max();
		auto consider = [&](const Part& p) {
			const bool better =
			    (p.released && !victim_released) || (p.released == victim_released && p.order < victim_order);
			if (victim == 0 || better) {
				victim = p.voice;
				victim_released = p.released;
				victim_order = p.order;
			}
		};
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (live_[s] && !parts_[s].leaving) {
				consider(parts_[s]);
			}
		}
		for (std::size_t w = 0; w < waiting_count_; ++w) {
			consider(waiting_[w]);
		}
		if (victim == 0) {
			return 0;
		}
		return leave(victim);
	}

	/// Marks @p voice's live parts leaving and fades them from sample @p at, and drops its waiting parts. @return The
	/// parts it takes.
	std::size_t leave(VoiceId voice, uint32_t at = 0) {
		std::size_t taken = 0;
		bool dropped = false;
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (!live_[s] || parts_[s].leaving || parts_[s].voice != voice) {
				continue;
			}
			++taken;
			if (parts_[s].entering && at <= parts_[s].entry) {
				// Faded before it starts: it never sounds
				parts_[s] = Part{};
				live_[s] = false;
				--live_count_;
				dropped = true;
				continue;
			}
			const uint32_t lane_at = lane_offset(parts_[s], at);
			parts_[s].leaving = true;
			parts_[s].faded = false;
			apply_to_state(s, [&](Lane& lane) { lane.ramp = GainRamp::falling(lane.ramp, fade_samples_, lane_at); });
		}
		std::size_t kept = 0;
		for (std::size_t w = 0; w < waiting_count_; ++w) {
			Part& part = waiting_[w];
			if (part.voice != voice) {
				waiting_[kept++] = part;
				continue;
			}
			++taken;
			if (at > part.on.offset) {
				// It starts before the fade: it sounds until then
				part.choke_at = part.choked ? std::min(part.choke_at, at) : at;
				part.choked = true;
				waiting_[kept++] = part;
				continue;
			}
			dropped = true; // it never sounds
		}
		waiting_count_ = kept;
		// A voice that never started is gone now: the next edge names it retired, as it names a voice whose parts
		// finished.
		if (dropped) {
			name_dropped(voice);
		}
		return taken;
	}

	/// Names @p voice retired at the next edge, once, when no part of it is left.
	void name_dropped(VoiceId voice) {
		if (voice_sounds_elsewhere(voice, capacity_)) {
			return;
		}
		for (std::size_t d = 0; d < dropped_count_; ++d) {
			if (dropped_[d] == voice) {
				return;
			}
		}
		deluge::contract::audit(dropped_count_ < 2 * capacity_);
		dropped_[dropped_count_++] = voice;
	}

	/// Whether a live or waiting part other than the one in @p slot belongs to @p voice.
	[[nodiscard]] bool voice_sounds_elsewhere(VoiceId voice, std::size_t slot) const {
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (s != slot && live_[s] && parts_[s].voice == voice) {
				return true;
			}
		}
		for (std::size_t w = 0; w < waiting_count_; ++w) {
			if (waiting_[w].voice == voice) {
				return true;
			}
		}
		return false;
	}

	/// Frees the parts that finished in the last block, and the leaving parts whose ramp has ended.
	void retire() {
		retired_count_ = 0;
		for (std::size_t d = 0; d < dropped_count_; ++d) {
			retired_[retired_count_++] = dropped_[d];
		}
		dropped_count_ = 0;
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (!live_[s]) {
				continue;
			}
			bool done = (parts_[s].leaving && parts_[s].faded) || parts_[s].done_ahead;
			if (!done) {
				with_bank(parts_[s].at, [&](auto& bank) { done = lane_finished(bank, parts_[s].at.lane); });
			}
			if (done) {
				const VoiceId voice = parts_[s].voice;
				vacate(parts_[s].at);
				if (!voice_sounds_elsewhere(voice, s)) {
					retired_[retired_count_++] = voice;
				}
				parts_[s] = Part{};
				live_[s] = false;
				--live_count_;
			}
		}
	}

	/// Each part in @p bank gets its block controls (a part running ahead gets its own there).
	template <class B, class Controls>
	void write_controls(B& bank, const Controls& controls) {
		using V = std::remove_cvref_t<decltype(bank.buffer[0])>;
		constexpr std::size_t kLanes = std::tuple_size_v<decltype(bank.part)>;
		if constexpr (std::invocable<const Controls&, const std::array<const Part*, kLanes>&, BlocksT<V>&,
		                             PartStateT<V>&, std::span<PartSettings, kLanes>>) {
			// The whole bank at once: its parts (null for an empty lane, which vacate() left at its defaults)
			std::array<const Part*, kLanes> parts{};
			for (std::size_t k = 0; k < kLanes; ++k) {
				parts[k] = bank.part[k] == kEmpty ? nullptr : &parts_[bank.part[k]];
			}
			const std::span<PartSettings, kLanes> settings{bank_settings_.data(), kLanes};
			for (PartSettings& s : settings) {
				s.changed = false;
				s.release = false;
			}
			controls(std::as_const(parts), bank.block, bank.part_state, settings);
			for (std::size_t k = 0; k < kLanes; ++k) {
				if (parts[k] != nullptr && settings[k].changed) {
					take_settings(bank, k, *parts[k], settings[k]);
				}
			}
		}
		else {
			for (std::size_t k = 0; k < kLanes; ++k) {
				if (bank.part[k] != kEmpty) {
					take_controls(bank, k, std::as_const(parts_[bank.part[k]]), controls);
				}
			}
		}
	}

	/// Lane @p k of @p bank, @p part 's, takes the settings @p mine hands it (and is released again when it asks).
	template <class B>
	void take_settings(B& bank, std::size_t k, const Part& part, const PartSettings& mine) {
		Lane lane = read_lane(bank, k);
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			(
			    [&] {
				    if constexpr (has_settings<Stages>) {
					    std::get<I>(lane.coefficients) =
					        coefficients_for<Stages>(std::get<I>(shared_), std::get<I>(mine.settings), part.on);
				    }
			    }(),
			    ...);
		}(std::index_sequence_for<Stages...>{});
		if (mine.release) {
			release_hooks(lane, 0);
		}
		write_lane(bank, k, lane);
	}

	/// Each lane's mix gains for @p bank, from a gain callable that takes a part or a whole bank.
	template <class B, class Gain>
	[[nodiscard]] auto lane_gains(const B& bank, const Gain& gain) const {
		using V = std::remove_cvref_t<decltype(bank.buffer[0])>;
		constexpr std::size_t kLanes = std::tuple_size_v<decltype(bank.part)>;
		std::array<StereoGain, kLanes> out{};
		if constexpr (std::invocable<const Gain&, const std::array<const Part*, kLanes>&, const PartStateT<V>&>) {
			std::array<const Part*, kLanes> parts{};
			for (std::size_t k = 0; k < kLanes; ++k) {
				parts[k] = bank.part[k] == kEmpty ? nullptr : &parts_[bank.part[k]];
			}
			out = gain(std::as_const(parts), bank.part_state);
		}
		else {
			for (std::size_t k = 0; k < kLanes; ++k) {
				if (bank.part[k] != kEmpty) {
					out[k] = gain(std::as_const(parts_[bank.part[k]]));
				}
			}
		}
		return out;
	}

	/// Lane @p k of @p bank, @p part 's, takes its block controls, and its own settings when the controls hand some.
	template <class B, class Controls>
	void take_controls(B& bank, std::size_t k, const Part& part, const Controls& controls) {
		Blocks blocks{};
		if constexpr (std::invocable<const Controls&, const Part&, Blocks&, PartSettings&>) {
			PartSettings& mine = bank_settings_[0];
			mine.changed = false;
			mine.release = false;
			controls(part, blocks, mine);
			if (mine.changed) {
				take_settings(bank, k, part, mine);
			}
		}
		else {
			controls(part, blocks);
		}
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			(dsp::place_lane(std::get<I>(bank.block), k, std::get<I>(blocks)), ...);
		}(std::index_sequence_for<Stages...>{});
	}

	template <std::size_t I>
	using Stage = std::tuple_element_t<I, Chain>;

	/// The block edge: retire, take a due Shared, admit, lay out.
	void edge() {
		retire();
		take_shared();
		admit();
		layout();
	}

	/// Takes a Shared set since the last edge. An edit that changes it marks the parts that cross over this block:
	/// those that sounded and are not leaving. A part admitted now starts under the new one; a part still to run ahead,
	/// which started under the old one, has its changed stages started afresh under the new one; a leaving part
	/// switches, already fading.
	void take_shared() {
		if (!shared_due_) {
			return;
		}
		shared_due_ = false;
		old_shared_ = shared_;
		shared_ = next_shared_;
		if (next_change_ == Change::InPlace || old_shared_ == shared_) {
			return;
		}
		for (std::size_t s = 0; s < capacity_; ++s) {
			if (!live_[s] || parts_[s].leaving) {
				continue;
			}
			if (parts_[s].entering) {
				restart_lane(pending_[s], parts_[s]);
				continue;
			}
			parts_[s].crossfading = true;
			crossfading_ = true;
		}
	}

	/// After a block: no part crosses over any longer, and every release that was due has landed in a lane that
	/// rendered (a part still to run ahead keeps its own).
	void end_block() {
		if (!crossfading_ && !releases_due_) {
			return;
		}
		bool still_due = false;
		for (std::size_t s = 0; s < capacity_; ++s) {
			parts_[s].crossfading = false;
			if (parts_[s].release_due && !(live_[s] && parts_[s].entering)) {
				parts_[s].release_due = false;
			}
			still_due = still_due || parts_[s].release_due;
		}
		crossfading_ = false;
		releases_due_ = still_due;
	}

	/// Whether a lane of @p bank crosses over this block.
	template <class B>
	[[nodiscard]] bool holds_crossfading(const B& bank) const {
		return std::ranges::any_of(bank.part, [&](int16_t s) { return s != kEmpty && parts_[s].crossfading; });
	}

	/// The scratch made a copy of @p bank: one bank crosses over at a time, so every width shares it.
	template <class B>
	[[nodiscard]] B* copy_to_scratch(const B& bank) {
		if constexpr (std::same_as<B, Poly4Bank>) {
			return std::construct_at(&scratch_.poly4, bank);
		}
		else if constexpr (std::same_as<B, Poly2Bank>) {
			return std::construct_at(&scratch_.poly2, bank);
		}
		else {
			return std::construct_at(&scratch_.mono, bank);
		}
	}

	/// One live bank's block into @p sink: its controls written, then rendered. A bank holding a part that crosses
	/// over renders twice: a copy, holding last block's controls, under the old Shared with each crossing lane falling
	/// 1 → 0 over the block (every other lane silent), into the sink first; then the bank, its crossing lanes' changed
	/// stages started afresh for their notes, rising 0 → 1. A sink that keeps the block adds the copy's crossing lanes
	/// in.
	/// The bank render is inlined here, its one hot call per width (out of line, a fused loop runs slower); the
	/// crossing render, rare, is a function of its own.
	/// @p make_sink(bank) is called after the bank's controls are written: its gains may read this block's controls.
	template <class B, class Controls, class MakeSink>
	[[gnu::always_inline]] void render_live_bank(B& bank, std::size_t n, const Controls& controls,
	                                             const MakeSink& make_sink) {
		B* old = nullptr;
		if (crossfading_ && holds_crossfading(bank)) [[unlikely]] {
			old = prepare_old(bank, n);
		}
		write_controls(bank, controls);
		if constexpr (kLineBound > 0) {
			if (old != nullptr) [[unlikely]] {
				// The copy writes a line stage's line before the bank reads it: up to the last line stage both render
				// with this block's controls, so they write the same samples.
				[&]<std::size_t... I>(std::index_sequence<I...>) {
					((std::get<I>(old->block) = std::get<I>(bank.block)), ...);
				}(std::make_index_sequence<kLineBound>{});
			}
		}
		const auto sink = make_sink(bank);
		using Sink = decltype(sink);
		if (old != nullptr) [[unlikely]] {
			render_old(*old, n, sink);
		}
		render_bank(bank, n, sink, shared_);
		if constexpr (Sink::kKeepsBuffer) {
			if (old != nullptr) {
				add_crossing(bank, *old, n);
			}
		}
	}

	/// The stereo sink of @p bank's block: each part's gains from @p gain, gliding from last block's (a part's first
	/// block, and an empty lane, take theirs at once); the bank keeps this block's for the next.
	template <class B, class Gain>
	[[nodiscard]] auto stereo_sink(B& bank, std::size_t n, const Gain& gain, std::span<dsp::f32> left,
	                               std::span<dsp::f32> right) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using V = std::remove_cvref_t<decltype(bank.buffer[0])>;
		ToStereo<V> sink{.left = left.data(), .right = right.data()};
		const auto samples = static_cast<dsp::f32>(n);
		const auto gains = lane_gains(bank, gain);
		for (std::size_t k = 0; k < bank.part.size(); ++k) {
			const bool empty = bank.part[k] == kEmpty;
			const StereoGain g = empty ? StereoGain{.left = 0.f, .right = 0.f} : gains[k];
			const bool known = take<dsp::f32>(bank.gain_known, k) > 0.f && !empty;
			const dsp::f32 from_left = known ? take<dsp::f32>(bank.gain_left, k) : g.left;
			const dsp::f32 from_right = known ? take<dsp::f32>(bank.gain_right, k) : g.right;
			set_lane_value(sink.left_gain, k, from_left);
			set_lane_value(sink.right_gain, k, from_right);
			set_lane_value(sink.left_step, k, (g.left - from_left) / samples);
			set_lane_value(sink.right_step, k, (g.right - from_right) / samples);
			dsp::place_lane(bank.gain_left, k, g.left);
			dsp::place_lane(bank.gain_right, k, g.right);
			dsp::place_lane(bank.gain_known, k, empty ? 0.f : 1.f);
		}
		return sink;
	}

	/// The old side of a crossing @p bank: a copy of it (holding last block's controls), each crossing lane falling
	/// 1 → 0 over the block and every other lane parked (silent by the stage contract); the bank's crossing lanes
	/// restart and rise. @return The copy.
	template <class B>
	[[gnu::noinline]] B* prepare_old(B& bank, std::size_t n) {
		// The copy and the bank both render a line stage over its slot's line this block: sound only while every stage
		// up to it carries on (its Shared unchanged), so both give it the same input; render_live_bank gives them the
		// same controls.
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			((I < kLineBound ? deluge::contract::audit(std::get<I>(old_shared_) == std::get<I>(shared_)) : void()),
			 ...);
		}(std::index_sequence_for<Stages...>{});
		B* old = copy_to_scratch(bank);
		const auto samples = static_cast<dsp::f32>(n);
		for (std::size_t k = 0; k < bank.part.size(); ++k) {
			if (bank.part[k] == kEmpty || !parts_[bank.part[k]].crossfading) {
				write_lane(*old, k, Lane{});
				continue;
			}
			write_ramp(*old, k, GainRamp::falling(read_ramp(bank, k), samples, 0));
			Lane lane = read_lane(bank, k);
			restart_lane(lane, parts_[bank.part[k]]);
			lane.ramp = {.from = 0.f, .step = 1.f / samples, .start = 0.f};
			write_lane(bank, k, lane);
		}
		old->ramping = true;
		return old;
	}

	/// @p old, prepare_old's copy, under the old Shared into @p sink (into its own buffer for a sink that keeps the
	/// block).
	template <class B, class Sink>
	[[gnu::noinline]] void render_old(B& old, std::size_t n, const Sink& sink) {
		// The copy always ramps (its crossing lanes fall, the rest are silent)
		if constexpr (Sink::kKeepsBuffer) {
			render_ramped(old, n, ToBuffer<B>{&old}, old_shared_, false);
		}
		else {
			render_ramped(old, n, sink, old_shared_, false);
		}
	}

	/// In @p lane, @p part's: each stage whose Shared changed starts afresh for its note, under the new Shared and the
	/// current settings (a stage with settings takes the sound's current ones), released again where its note is off
	/// (on the release's own sample while it is still to land, else at once); the rest carry on.
	void restart_lane(Lane& lane, const Part& part) const {
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			(
			    [&] {
				    if (std::get<I>(old_shared_) == std::get<I>(shared_)) {
					    return;
				    }
				    std::get<I>(lane.coefficients) =
				        coefficients_for<Stages>(std::get<I>(shared_), std::get<I>(settings_), part.on);
				    std::get<I>(lane.state) = start_for<Stages>(std::get<I>(shared_), std::get<I>(settings_), part.on);
				    if constexpr (has_release<Stages>) {
					    if (part.released) {
						    Stages::release(std::get<I>(shared_), std::get<I>(lane.coefficients),
							                std::get<I>(lane.state), part.release_due ? part.release_at : 0);
					    }
				    }
			    }(),
			    ...);
		}(std::index_sequence_for<Stages...>{});
	}

	/// @p bank's kept block, each crossing lane plus @p old's.
	template <class B>
	void add_crossing(B& bank, const B& old, std::size_t n) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t k = 0; k < bank.part.size(); ++k) {
			if (bank.part[k] == kEmpty || !parts_[bank.part[k]].crossfading) {
				continue;
			}
			for (std::size_t i = 0; i < n; ++i) {
				dsp::place_lane(bank.buffer[i], k,
				                take<dsp::f32>(bank.buffer[i], k) + take<dsp::f32>(old.buffer[i], k));
			}
		}
	}

	template <class B>
	[[nodiscard]] static GainRamp read_ramp(const B& bank, std::size_t k) {
		return {.from = take<dsp::f32>(bank.ramp_from, k),
		        .step = take<dsp::f32>(bank.ramp_step, k),
		        .start = take<dsp::f32>(bank.ramp_start, k)};
	}
	template <class B>
	static void write_ramp(B& bank, std::size_t k, const GainRamp& r) {
		dsp::place_lane(bank.ramp_from, k, r.from);
		dsp::place_lane(bank.ramp_step, k, r.step);
		dsp::place_lane(bank.ramp_start, k, r.start);
	}

	/// @p f(bank) for each bank the layout uses, Poly4 banks first.
	template <class F>
	void for_each_live_bank(const F& f) {
		for (std::size_t b = 0; b < shapes_.poly4_banks(); ++b) {
			f(poly4_[b]);
		}
		if (shapes_.remainder == Width::Poly2) {
			f(poly2_);
		}
		else if (shapes_.remainder == Width::Mono) {
			f(mono_);
		}
	}

	/// After @p bank's block of @p n samples: each lane's ramp continued from sample @p n, a part whose ramp ended
	/// marked faded, and whether any lane still ramps.
	template <class B>
	void advance_ramps(B& bank, std::size_t n) {
		if (!bank.ramping) {
			return;
		}
		bool ramping = false;
		for (std::size_t k = 0; k < bank.part.size(); ++k) {
			const GainRamp next = read_ramp(bank, k).after(n);
			write_ramp(bank, k, next);
			if (next.ended() && bank.part[k] != kEmpty) {
				parts_[bank.part[k]].faded = true;
			}
			ramping = ramping || next.step != 0.f;
		}
		bank.ramping = ramping;
	}

	/// The sink for a part running ahead under render: it keeps no block (output() is 0 for a part not placed).
	struct Discard {
		static constexpr bool kKeepsBuffer = false;
		template <class V>
		void operator()(std::size_t /*i*/, const V& /*x*/) const {}
	};

	/// @p at, a sample of the next block, as @p part's own: a part not started yet starts on `entry`, so its hooks
	/// count from there (0 for one due before it starts).
	[[nodiscard]] static uint32_t lane_offset(const Part& part, uint32_t at) {
		if (!part.entering) {
			return at;
		}
		return at > part.entry ? at - part.entry : 0;
	}

	/// Each part noted on at a later sample k of this block (in slot order): from its started lane, alone in the entry
	/// bank, samples k..n into `sink_for(part)`'s sink; its stepped lane is placed at the next edge. One whose sample
	/// is past the block waits n less.
	template <class Controls, class SinkFor>
	void run_entries(std::size_t n, const Controls& controls, const SinkFor& sink_for) {
		for (std::size_t s = 0; s < capacity_; ++s) {
			Part& part = parts_[s];
			if (!live_[s] || !part.entering) {
				continue;
			}
			if (part.entry >= n) {
				part.entry -= static_cast<uint32_t>(n);
				continue;
			}
			entry_.ramping = false;
			write_lane(entry_, 0, pending_[s]);
			entry_.part[0] = static_cast<int16_t>(s);
			write_controls(entry_, controls);
			const auto sink = sink_for(std::as_const(part));
			render_bank(entry_, n - part.entry, sink, shared_);
			entry_.part[0] = kEmpty;
			part.done_ahead = lane_finished(entry_, 0);
			pending_[s] = read_lane(entry_, 0);
			// The gains it mixed with, which its next block glides from
			if constexpr (requires { sink.left_gain; }) {
				pending_[s].gain_left = sink.left_gain;
				pending_[s].gain_right = sink.right_gain;
				pending_[s].gain_known = 1.f;
			}
			part.entering = false;
		}
	}

	/// The sink that keeps a bank's block in its buffer, for output().
	template <class B>
	struct ToBuffer {
		static constexpr bool kKeepsBuffer = true;
		B* bank;
		template <class V>
		[[gnu::always_inline]] void operator()(std::size_t i, const V& x) const {
			bank->buffer[i] = x;
		}
		/// Samples @p i to i + 3 of a Mono bank, at once.
		[[gnu::always_inline]] void put4(std::size_t i, dsp::Pack<dsp::f32, 4> x) const { x.store(&bank->buffer[i]); }
	};

	/// The sink that adds a bank's lanes, times their gains, into a stereo mix: a parked lane's gain is 0.
	template <class V>
	struct ToStereo {
		static constexpr bool kKeepsBuffer = false;
		mutable V left_gain{0.f}; ///< At the next sample: they move by their steps after each.
		mutable V right_gain{0.f};
		V left_step{0.f}; ///< Per sample; 0 while the gains hold, so they stay exact.
		V right_step{0.f};
		dsp::f32* left = nullptr;
		dsp::f32* right = nullptr;
		/// Sample @p i, the samples coming in order (in the fused and the stage-by-stage render alike).
		[[gnu::always_inline]] void operator()(std::size_t i, const V& x) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			left[i] += sum_lanes(x * left_gain);   // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
			right[i] += sum_lanes(x * right_gain); // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
			left_gain = left_gain + left_step;
			right_gain = right_gain + right_step;
		}
		/// Samples @p i to i + 3 of a Mono bank at once: the gains stepped as four calls step them, each sample's
		/// product and sum as one call's.
		[[gnu::always_inline]] void put4(std::size_t i, dsp::Pack<dsp::f32, 4> x) const
		requires std::same_as<V, dsp::f32>
		{
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			using P = dsp::Pack<dsp::f32, 4>;
			const auto gains = [](V& gain, V step) {
				const V g0 = gain;
				const V g1 = g0 + step;
				const V g2 = g1 + step;
				const V g3 = g2 + step;
				gain = g3 + step;
				return P::of(g0, g1, g2, g3);
			};
			const P l = gains(left_gain, left_step);
			const P r = gains(right_gain, right_step);
			(P::load(left + i) + (x * l)).store(left + i);   // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
			(P::load(right + i) + (x * r)).store(right + i); // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
		}
	};
	static void set_lane_value(dsp::f32& v, std::size_t /*k*/, dsp::f32 x) { v = x; }
	template <std::size_t N>
	static void set_lane_value(dsp::Pack<dsp::f32, N>& v, std::size_t k, dsp::f32 x) {
		v.set(k, x);
	}

	/// One bank's block: the stages before kFusedFrom a whole block each into the buffer, then the steppable tail
	/// fused, each sample through every tail stage in order and into @p sink (`sink(i, x)`); with no tail, the buffer
	/// into @p sink.
	/// One function per bank width and sink: render_plain, or render_ramped for a bank with a lane ramping. Each takes
	/// its sink by value, so its loop holds the sink's pointers and gains in registers, and has the fused render
	/// inlined in it.
	template <class B, class Sink>
	[[gnu::always_inline]] void render_bank(B& bank, std::size_t n, const Sink& sink, const Shared& shared) {
		if (bank.ramping) [[unlikely]] {
			render_ramped(bank, n, sink, shared, true);
		}
		else {
			render_plain(bank, n, sink, shared);
		}
	}

	/// @p bank's block into @p sink. A sink that keeps the block is made here from @p bank, so the compiler sees its
	/// stores land in the bank's buffer and nowhere else: the loop keeps the coefficients and state in registers.
	template <class B, class Sink>
	[[gnu::noinline]] void render_plain(B& bank, std::size_t n, Sink sink, const Shared& shared) {
		if constexpr (Sink::kKeepsBuffer) {
			render_bank_into(bank, n, ToBuffer<B>{&bank}, shared);
		}
		else {
			render_bank_into(bank, n, sink, shared);
		}
	}

	/// @p bank's block through its ramps into @p sink; @p advance false renders a scratch copy, whose ramps and parts
	/// are not the pool's.
	template <class B, class Sink>
	[[gnu::noinline]] void render_ramped(B& bank, std::size_t n, Sink sink, const Shared& shared, bool advance) {
		if constexpr (deluge::contract::kAudit) {
			ramped_ = true;
		}
		if constexpr (Sink::kKeepsBuffer) {
			render_bank_into(bank, n, Ramped<B, ToBuffer<B>>{.bank = &bank, .sink = ToBuffer<B>{&bank}}, shared);
		}
		else {
			render_bank_into(bank, n, Ramped<B, Sink>{.bank = &bank, .sink = sink}, shared);
		}
		if (advance) {
			advance_ramps(bank, n);
		}
	}

	/// The sink @p Sink with each lane's block times its ramp first: a ramping bank's.
	template <class B, class Sink>
	struct Ramped {
		static constexpr bool kKeepsBuffer = false; // the buffer is ramped as it leaves: a block-only chain's too
		const B* bank;
		Sink sink;
		template <class V>
		[[gnu::always_inline]] void operator()(std::size_t i, const V& x) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			sink(i,
			     x * GainRamp::gain(bank->ramp_from, bank->ramp_step, bank->ramp_start, V{static_cast<dsp::f32>(i)}));
		}
	};

	/// render_bank's block, into @p sink.
	template <class B, class Sink>
	[[gnu::always_inline]] void render_bank_into(B& bank, std::size_t n, const Sink& sink, const Shared& shared) {
		auto io = std::span{bank.buffer.data(), n};
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			(
			    [&] {
				    if constexpr (has_lines<Stage<I>>) {
					    deluge::contract::audit(lines_.base != nullptr);
					    Stage<I>::render_block(std::get<I>(shared), std::get<I>(bank.coefficients),
						                       std::get<I>(bank.block), std::get<I>(bank.state), io, lines_);
				    }
				    else {
					    Stage<I>::render_block(std::get<I>(shared), std::get<I>(bank.coefficients),
						                       std::get<I>(bank.block), std::get<I>(bank.state), io);
				    }
			    }(),
			    ...);
		}(std::make_index_sequence<kFusedFrom>{});
		if constexpr (kFusedFrom < sizeof...(Stages)) {
			render_tail(bank, n, sink, shared, std::make_index_sequence<sizeof...(Stages) - kFusedFrom>{});
		}
		else if constexpr (!Sink::kKeepsBuffer) {
			for (std::size_t i = 0; i < n; ++i) {
				sink(i, bank.buffer[i]);
			}
		}
	}

	/// The steppable tail, stages kFusedFrom + J: each block's begin, then the loop in pieces. Each stage keeps its own
	/// runs, entering its next (run_length over the samples left, then prepare_run) only where its last one ended, as
	/// it does rendering its block alone; a piece ends where any stage's run does. In a piece each stage's state is
	/// stepped as a loop copy (what its step touches), as Poly steps a kernel, and written back after.
	template <class B, class Sink, std::size_t... J>
	[[gnu::always_inline]] void render_tail(B& bank, std::size_t n, const Sink& sink, const Shared& shared,
	                                        std::index_sequence<J...> /*tail*/) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using V = std::remove_cvref_t<decltype(bank.buffer[0])>;
		constexpr std::size_t kF = kFusedFrom;
		const auto prepared =
		    std::tuple{Stage<kF + J>::begin(std::get<kF + J>(shared), std::get<kF + J>(bank.coefficients),
			                                std::get<kF + J>(bank.block), std::get<kF + J>(bank.state), n)...};
		with_steppers(
		    shared, std::index_sequence<kF + J...>{}, [&](const auto&... steppers) __attribute__((always_inline)) {
			    using Steppers = std::tuple<std::remove_cvref_t<decltype(steppers)>...>;
			    // The first of the trailing look-ahead steppers: a Mono bank with look-ahead steps them a group at a
			    // time, the stages before them exactly. sizeof...(J) (none) for a bank that does not look ahead.
			    constexpr std::size_t kP = [] {
				    if constexpr (std::same_as<V, dsp::f32> && kLooksAhead) {
					    return look_ahead_from<Steppers>(std::index_sequence<J...>{});
				    }
				    else {
					    return sizeof...(J);
				    }
			    }();
			    // Each look-ahead stepper's look for the block (NoStep before kP)
			    auto looks = std::tuple{[&] {
				    if constexpr (J >= kP) {
					    return std::tuple_element_t<J, Steppers>::look(
					        std::get<kF + J>(bank.coefficients), std::get<kF + J>(bank.block), std::get<J>(prepared));
				    }
				    else {
					    return NoStep{};
				    }
			    }()...};
			    std::array<std::size_t, sizeof...(J)> run_left{}; // Each stage's samples left in its run; 0 at its end.
			    std::size_t i = 0;
			    const auto enter = [&]<std::size_t K> {
				    if (run_left[K] == 0) {
					    run_left[K] =
					        Stage<kF + K>::run_length(std::get<kF + K>(shared), std::get<kF + K>(bank.coefficients),
							                          std::get<kF + K>(bank.state), n - i);
					    Stage<kF + K>::prepare_run(std::get<kF + K>(shared), std::get<kF + K>(bank.coefficients),
						                           std::get<kF + K>(bank.state), run_left[K]);
					    if constexpr (K >= kP) {
						    std::tuple_element_t<K, Steppers>::look_run(
						        std::get<K>(looks), std::get<kF + K>(bank.coefficients), std::get<kF + K>(bank.state));
					    }
				    }
			    };
			    // Sample t through the tail's stages [kFrom, kTo), from x
			    const auto step_through = [&]<std::size_t kFrom, std::size_t kTo>(V x, auto& looped) {
				    (
				        [&] {
					        if constexpr (J >= kFrom && J < kTo) {
						        x = steppers.template step<V>(std::get<kF + J>(bank.coefficients),
								                              std::get<kF + J>(bank.block), std::get<J>(prepared),
								                              std::get<J>(looped), x);
					        }
				        }(),
				        ...);
				    return x;
			    };
			    while (i < n) {
				    (enter.template operator()<J>(), ...);
				    const std::size_t m = std::min({run_left[J]...});
				    deluge::contract::audit(m > 0);
				    auto looped = std::tuple{dsp::looped_state(std::get<kF + J>(bank.state))...};
				    const std::size_t end = i + m;
				    const auto exact_piece = [&] [[gnu::always_inline]] {
					    for (; i < end; ++i) {
						    V x{0.f};
						    if constexpr (kF > 0) {
							    x = bank.buffer[i];
						    }
						    ((x = steppers.template step<V>(std::get<kF + J>(bank.coefficients),
							                                std::get<kF + J>(bank.block), std::get<J>(prepared),
							                                std::get<J>(looped), x)),
							 ...);
						    sink(i, x);
					    }
				    };
				    // A Poly bank's look-ahead piece is never instantiated: it loads the bank's buffer as packs of four
				    if constexpr (!kLooksAhead || !std::same_as<V, dsp::f32>) {
					    exact_piece();
				    }
				    else {
					    if constexpr (kP == sizeof...(J)) {
						    exact_piece();
					    }
					    else {
						    // The input of stage kP: the stages before it a whole piece into the buffer
						    constexpr bool kFromBuffer = kF > 0 || kP > 0;
						    if constexpr (kP > 0) {
							    for (std::size_t t = i; t < end; ++t) {
								    V x{0.f};
								    if constexpr (kF > 0) {
									    x = bank.buffer[t];
								    }
								    bank.buffer[t] = step_through.template operator()<0, kP>(x, looped);
							    }
						    }
						    using P4 = dsp::Pack<dsp::f32, 4>;
						    for (const std::size_t groups = i + ((end - i) & ~std::size_t{3}); i < groups; i += 4) {
							    P4 x{0.f};
							    if constexpr (kFromBuffer) {
								    x = P4::load(&bank.buffer[i]);
							    }
							    (
							        [&] {
								        if constexpr (J >= kP) {
									        x = std::tuple_element_t<J, Steppers>::step4(
									            std::get<J>(looks), std::get<kF + J>(bank.coefficients),
									            std::get<kF + J>(bank.block), std::get<J>(prepared),
									            std::get<J>(looped), x);
								        }
							        }(),
							        ...);
							    put4(sink, i, x);
						    }
						    for (; i < end; ++i) {
							    V x{0.f};
							    if constexpr (kFromBuffer) {
								    x = bank.buffer[i];
							    }
							    sink(i, step_through.template operator()<kP, sizeof...(J)>(x, looped));
						    }
					    }
				    }
				    (dsp::copy_stepped(std::get<kF + J>(bank.state), std::get<J>(looped)), ...);
				    ((run_left[J] -= m), ...);
			    }
		    });
	}

	/// The first of the tail's trailing steppers (stages kFusedFrom + J) that all have look-ahead forms; sizeof...(J)
	/// when the last has none.
	template <class Steppers, std::size_t... J>
	static consteval std::size_t look_ahead_from(std::index_sequence<J...> /*tail*/) {
		constexpr std::array<bool, sizeof...(J)> kForm{
		    look_ahead_stepper<std::tuple_element_t<J, Steppers>, Stage<kFusedFrom + J>>...};
		std::size_t p = sizeof...(J);
		while (p > 0 && kForm[p - 1]) {
			--p;
		}
		return p;
	}

	/// Samples @p i to i + 3 of a Mono bank into @p sink: at once where it takes a pack, else one at a time.
	template <class Sink>
	[[gnu::always_inline]] static void put4(const Sink& sink, std::size_t i, dsp::Pack<dsp::f32, 4> x) {
		if constexpr (requires { sink.put4(i, x); }) {
			sink.put4(i, x);
		}
		else {
			sink(i, x.get(0));
			sink(i + 1, x.get(1));
			sink(i + 2, x.get(2));
			sink(i + 3, x.get(3));
		}
	}

	/// Calls @p f with the steppers of stages K..., each stage's mode fixed by its with_stepper.
	template <std::size_t K, std::size_t... Rest, class F, class... Got>
	[[gnu::always_inline]] void with_steppers(const Shared& shared, std::index_sequence<K, Rest...> /*stages*/,
	                                          const F& f, const Got&... got) const {
		Stage<K>::with_stepper(std::get<K>(shared), [&](const auto& stepper) __attribute__((always_inline)) {
			if constexpr (sizeof...(Rest) == 0) {
				f(got..., stepper);
			}
			else {
				with_steppers(shared, std::index_sequence<Rest...>{}, f, got..., stepper);
			}
		});
	}

	CostTable costs_;
	std::size_t polyphony_;
	std::size_t capacity_; ///< polyphony_ + kFadeSlots.
	dsp::f32 fade_samples_ = static_cast<dsp::f32>(kMaxBlock);
	Shared shared_{};
	Shared old_shared_{};  ///< The Shared before the last edge's change: a crossing bank's old render reads it.
	Shared next_shared_{}; ///< set_shared's, taken at the next edge.
	Change next_change_ = Change::InPlace;
	bool shared_due_ = false;   ///< set_shared since the last edge.
	bool crossfading_ = false;  ///< A part crosses over this block.
	bool releases_due_ = false; ///< A part's release_due is set.
	Settings settings_{};
	Lines lines_{}; ///< The slots' lines, for a chain with a line stage.
	/// The controls' scratch for parts' own settings, a lane's each: no copy a block.
	std::array<PartSettings, 4> bank_settings_{};
	std::span<Part> parts_;
	std::span<bool> live_;
	std::span<Lane> pending_; ///< An admitted part's started lane until layout places it.
	std::span<bool> moves_;   ///< layout()'s scratch: the parts it places.
	std::size_t live_count_ = 0;
	std::span<Part> waiting_;    ///< Parts noted on since the last edge, in order.
	std::span<VoiceId> retired_; ///< The voices whose last part the last edge retired.
	std::size_t retired_count_ = 0;
	std::span<VoiceId> dropped_; ///< Voices dropped before they started, named retired at the next edge.
	std::size_t dropped_count_ = 0;
	std::size_t waiting_count_ = 0;
	VoiceId last_voice_ = 0;
	Shapes shapes_{};
	std::size_t moved_lanes_ = 0; ///< Lanes moved between banks.
	std::span<Poly4Bank> poly4_;
	Poly2Bank poly2_{};
	MonoBank mono_{};
	MonoBank entry_{}; ///< Where a part noted on mid-block runs ahead, alone.
	/// A crossing bank's copy, rendered under the old Shared: the bank's own width.
	union Scratch {
		Poly4Bank poly4;
		Poly2Bank poly2;
		MonoBank mono;
	} scratch_{.poly4 = {}};
	// The audit's bookkeeping, kept and read only where audits run; present in every build so the pool's layout does
	// not depend on the switch.
	bool outputs_current_ = true; ///< Whether the banks hold the last block, for output().
	bool ramped_ = false;         ///< A bank rendered through its ramps this block.
};

} // namespace deluge::instruments::modern::audio::pool
