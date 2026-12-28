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

/// @file
/// @brief The Wavetable FM cases' rigs, setup and blocks: WfmStage over 1, 2 or 4 parts, each recipe's sound.

#include "bench/cases.h"

#include "board_config.h" // PLACE_SDRAM_BSS
#include "memory/heaps.h"
import deluge.instruments.modern.audio.pool;

import std.compat;
import deluge.base.contract;
import deluge.dsp.fp.osc;
import deluge.dsp.fp.envelope;
import deluge.dsp.fp.wavetable;
using namespace deluge::site::literals;

namespace deluge::bench {

namespace {

namespace wt = dsp::fp::wavetable;
using instruments::modern::audio::pool::kWfmOps;
using instruments::modern::audio::pool::WfmShape;
using instruments::modern::audio::pool::WfmSound;
using instruments::modern::audio::pool::WfmStage;

constexpr uint32_t kTableFrames = 64;
constexpr dsp::f32 kSampleRate = 44100.f;

/// The wfm cases' table, in SDRAM as a loaded table's bands are.
alignas(16) PLACE_SDRAM_BSS std::array<int16_t, wt::table_samples(kTableFrames)> wfm_table_samples;

/// @brief A 64-frame table in the built layout, its samples a hash of (frame, band, index), each band's gain 2^−15:
/// the read costs what a built table's does without linking the table builder. Written once.
[[nodiscard]] const wt::View* wfm_table() {
	static wt::View view{};
	if (view.frames == kTableFrames) {
		return &view;
	}
	for (std::size_t b = 0; b < dsp::fp::kSawBands; ++b) {
		int16_t* band = wfm_table_samples.data() + wt::band_offset(kTableFrames, b);
		for (uint32_t j = 0; j < wt::stored_frames(kTableFrames); ++j) {
			int16_t* row = band + (j * wt::row_samples(b));
			for (std::size_t n = 0; n < dsp::fp::band_size(b); ++n) {
				uint32_t h = (j * 0x85EBCA77U) ^ (static_cast<uint32_t>(b) * 0x27D4EB2FU)
				             ^ (static_cast<uint32_t>(n) * 0xC2B2AE3DU);
				h ^= h >> 16;
				h *= 0x85EBCA6BU;
				h ^= h >> 13;
				row[n] = static_cast<int16_t>(h >> 16);
			}
			row[dsp::fp::band_size(b)] = row[0];
		}
		view.gain[b] = 0x1p-15f;
	}
	view.samples = wfm_table_samples.data();
	view.frames = kTableFrames;
	return &view;
}

/// The sound of @p recipe: the operators @p on, those in @p tables WAVETABLE, the cells given.
[[nodiscard]] WfmSound sound_of(std::initializer_list<int> on, std::initializer_list<int> tables,
                                std::initializer_list<std::array<int, 2>> phase,
                                std::initializer_list<std::array<int, 2>> position) {
	WfmSound s;
	s.ops = {};
	s.phase_cells = {};
	for (const int k : on) {
		s.ops[static_cast<std::size_t>(k)].on = true;
	}
	for (const int k : tables) {
		s.ops[static_cast<std::size_t>(k)].shape = WfmShape::Wavetable;
		s.ops[static_cast<std::size_t>(k)].table = wfm_table();
	}
	for (const auto& c : phase) {
		s.phase_cells[static_cast<std::size_t>(c[0])][static_cast<std::size_t>(c[1])] = true;
	}
	for (const auto& c : position) {
		s.position_cells[static_cast<std::size_t>(c[0])][static_cast<std::size_t>(c[1])] = true;
	}
	return s;
}

[[nodiscard]] WfmSound recipe_sound(WfmRecipe recipe) {
	switch (recipe) {
	case WfmRecipe::ADDITIVE:
		return sound_of({0, 1, 2, 3, 4, 5}, {1, 3, 5}, {}, {});
	case WfmRecipe::STACK:
		return sound_of({0, 1, 2, 3, 4, 5}, {5}, {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}}, {});
	case WfmRecipe::FB2:
		return sound_of({0, 1, 2, 3, 4, 5}, {1, 3, 5}, {{0, 1}, {1, 0}, {1, 2}, {2, 3}, {3, 4}, {4, 5}}, {});
	case WfmRecipe::FB_ALL:
		return sound_of({0, 1, 2, 3, 4, 5}, {0, 2, 4}, {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 0}, {3, 3}}, {});
	case WfmRecipe::POSFB:
		return sound_of({0, 1, 2, 3}, {0, 1}, {{2, 0}, {3, 1}}, {{0, 0}, {1, 1}});
	case WfmRecipe::POSMOD:
		return sound_of({0, 1, 2, 3, 4, 5}, {0, 1}, {}, {{2, 0}, {3, 0}, {4, 1}, {5, 1}});
	}
	return WfmSound{};
}

/// One lane type's rig: the stage's Shared, block values and state, and the output block.
template <class V>
struct WfmRig {
	WfmStage::Shared shared{};
	WfmStage::BlockT<V> block{};
	WfmStage::StateT<V> state{};
	alignas(16) std::array<V, kMaxBlock> io{};
};

WfmRig<dsp::f32> rig1{};
WfmRig<dsp::Pack<dsp::f32, 2>> rig2{};
WfmRig<dsp::Pack<dsp::f32, 4>> rig4{};

template <std::size_t N>
[[nodiscard]] auto& rig_for() {
	if constexpr (N == 1) {
		return rig1;
	}
	else if constexpr (N == 2) {
		return rig2;
	}
	else {
		return rig4;
	}
}

/// Each lane's controls: 110 Hz · 1.5^lane, ratios 1, 2, 3, ½, 1.5 and 5, position 0.35 + 0.15·lane, every depth ½.
template <class V>
[[nodiscard]] instruments::modern::audio::pool::WfmPartControlsT<V> controls() {
	constexpr std::array<dsp::f32, kWfmOps> kRatio{1.f, 2.f, 3.f, 0.5f, 1.5f, 5.f};
	instruments::modern::audio::pool::WfmPartControlsT<V> c;
	for (std::size_t l = 0; l < dsp::kLanesOf<V>; ++l) {
		const dsp::f32 note = (110.f * std::pow(1.5f, static_cast<dsp::f32>(l))) / kSampleRate;
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			dsp::put_lane(c.op[k].frequency, l, note * kRatio[k]);
			dsp::put_lane(c.op[k].position, l, 0.35f + (0.15f * static_cast<dsp::f32>(l)));
			dsp::put_lane(c.op[k].out, l, 0.4f);
			dsp::put_lane(c.op[k].mod, l, 0.7f);
			dsp::put_lane(c.op[k].attack, l, 10.f);
			dsp::put_lane(c.op[k].decay, l, 1000.f);
			dsp::put_lane(c.op[k].sustain, l, 0.7f);
			dsp::put_lane(c.op[k].release, l, 1000.f);
			for (std::size_t i = 0; i < kWfmOps; ++i) {
				dsp::put_lane(c.phase_depth[k][i], l, 0.5f);
				dsp::put_lane(c.position_depth[k][i], l, 0.5f);
			}
		}
	}
	return c;
}

} // namespace

template <std::size_t N>
void WfmCase<N>::setup(std::size_t n) {
	using V = std::conditional_t<N == 1, dsp::f32, dsp::Pack<dsp::f32, N>>;
	flush_.enable();
	dsp::fp::build_saw_bands();
	auto& r = rig_for<N>();
	r.shared = instruments::modern::audio::pool::wfm_shared_for(recipe_sound(config_.recipe), config_.schedule);
	r.block = WfmStage::block<V>(r.shared, controls<V>());
	r.state = {};
	n_ = n;
}

template <std::size_t N>
void WfmCase<N>::block(std::size_t n) {
	using V = std::conditional_t<N == 1, dsp::f32, dsp::Pack<dsp::f32, N>>;
	[[maybe_unused]] const auto flush = flush_.scope();
	auto& r = rig_for<N>();
	WfmStage::render_block<V>(r.shared, {}, r.block, r.state, std::span<V>{r.io}.first(n));
}

template <std::size_t N>
dsp::f32 WfmCase<N>::peak() const {
	const auto& r = rig_for<N>();
	dsp::f32 p = 0.f;
	for (std::size_t i = 0; i < n_; ++i) {
		for (std::size_t l = 0; l < N; ++l) {
			const dsp::f32 x = std::fabs(dsp::lane_of(r.io[i], l));
			if (!std::isfinite(x)) {
				return x;
			}
			p = std::max(p, x);
		}
	}
	return p;
}

template class WfmCase<1>;
template class WfmCase<2>;
template class WfmCase<4>;

namespace {

constexpr std::size_t kSustainSamples = 8192;

/// @brief The pool, made in the app's on-chip heap as a host makes one (a pool with its fade slots is more than the
/// image's static on-chip RAM has room for).
class WfmHeapPool {
public:
	WfmHeapPool() = default;
	WfmHeapPool(const WfmHeapPool&) = delete;
	WfmHeapPool& operator=(const WfmHeapPool&) = delete;
	WfmHeapPool(WfmHeapPool&&) = delete;
	WfmHeapPool& operator=(WfmHeapPool&&) = delete;
	~WfmHeapPool() { reset(); }
	FloatWfmPool& emplace() {
		reset();
		void* memory = memory::alloc_fast(sizeof(FloatWfmPool), alignof(FloatWfmPool));
		deluge::contract::audit(memory != nullptr, "the bench image's heap holds the pool"_f);
		pool_ = std::construct_at(static_cast<FloatWfmPool*>(memory));
		return *pool_;
	}
	FloatWfmPool& operator*() const { return *pool_; }

private:
	void reset() {
		if (pool_ != nullptr) {
			std::destroy_at(pool_);
			memory::dealloc(pool_);
			pool_ = nullptr;
		}
	}
	FloatWfmPool* pool_ = nullptr;
};

WfmHeapPool wfm_pool_storage;
instruments::modern::audio::pool::WfmStage::Shared wfm_pool_shared{};

[[nodiscard]] WfmSound pool_sound(WfmPoolRecipe recipe) {
	switch (recipe) {
	case WfmPoolRecipe::BASE:
		return sound_of({0}, {}, {}, {});
	case WfmPoolRecipe::HELD2:
		return sound_of({0, 1}, {1}, {}, {});
	case WfmPoolRecipe::FM2:
		return sound_of({0, 1}, {}, {{1, 0}}, {});
	case WfmPoolRecipe::FM3:
		return sound_of({0, 1, 2}, {}, {{1, 0}, {2, 1}}, {});
	case WfmPoolRecipe::MOVING3:
		return sound_of({0, 1, 2}, {0}, {{1, 0}, {2, 1}}, {{2, 0}});
	}
	return WfmSound{};
}

/// One part's block values: its note's pitch, operators heard at 0.4 and sending at 0.7, every depth ½, the envelopes
/// held at 0.7 after a 10-sample attack; the SVF half open; the amplifier at 0.5.
[[nodiscard]] auto wfm_stage_block(const instruments::modern::audio::pool::NoteOn& on) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr std::array<dsp::f32, kWfmOps> kRatio{1.f, 2.f, 3.f, 0.5f, 1.5f, 5.f};
	const dsp::f32 note = (440.f * std::exp2((on.note - 69.f) / 12.f)) / kSampleRate;
	instruments::modern::audio::pool::WfmPartControlsT<dsp::f32> c;
	for (std::size_t k = 0; k < kWfmOps; ++k) {
		c.op[k] = {.frequency = note * kRatio[k],
		           .position = 0.5f,
		           .out = 0.4f,
		           .mod = 0.7f,
		           .attack = 10.f,
		           .decay = 1000.f,
		           .sustain = 0.7f,
		           .release = 1000.f};
		for (std::size_t i = 0; i < kWfmOps; ++i) {
			c.phase_depth[k][i] = 0.5f;
			c.position_depth[k][i] = 0.5f;
		}
	}
	return WfmStage::block<dsp::f32>(wfm_pool_shared, c);
}
void wfm_pool_controls(const FloatWfmPool::Part& part, FloatWfmPool::Blocks& blocks) {
	std::get<0>(blocks) = wfm_stage_block(part.on);
	std::get<1>(blocks) = instruments::modern::audio::pool::SvfStage::block({.cutoff = 0.2f, .q = 0.8f});
	std::get<2>(blocks).gain = 0.5f;
}

} // namespace

template <std::size_t kParts, WfmPoolRecipe kRecipe>
void WfmPoolCase<kParts, kRecipe>::setup(std::size_t n) {
	flush_.enable();
	dsp::fp::build_saw_bands();
	wfm_pool_shared = instruments::modern::audio::pool::wfm_shared_for(pool_sound(kRecipe));
	FloatWfmPool& pool = wfm_pool_storage.emplace();
	pool.set_shared({wfm_pool_shared, instruments::modern::audio::pool::SvfStage::Shared{},
	                 instruments::modern::audio::pool::AmpStage::Shared{}});
	pool.set_settings({instruments::modern::audio::pool::NoSettings{}, instruments::modern::audio::pool::NoSettings{},
	                   instruments::modern::audio::pool::AmpStage::SettingsT{
	                       .program = dsp::fp::Envelope::coefficients({.program = float_voice_program(0)})}});
	pool.set_fade_samples(static_cast<dsp::f32>(n));
	for (std::size_t p = 0; p < kParts; ++p) {
		std::ignore = pool.note_on({.note = 60.f + static_cast<dsp::f32>(p)}, static_cast<uint32_t>(p + 1));
	}
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	for (std::size_t done = 0; done < kSustainSamples; done += n) {
		pool.render(n, wfm_pool_controls);
	}
}

template <std::size_t kParts, WfmPoolRecipe kRecipe>
void WfmPoolCase<kParts, kRecipe>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	(*wfm_pool_storage).render(n, wfm_pool_controls);
}

template class WfmPoolCase<1, WfmPoolRecipe::BASE>;
template class WfmPoolCase<2, WfmPoolRecipe::BASE>;
template class WfmPoolCase<4, WfmPoolRecipe::BASE>;
template class WfmPoolCase<1, WfmPoolRecipe::HELD2>;
template class WfmPoolCase<2, WfmPoolRecipe::HELD2>;
template class WfmPoolCase<4, WfmPoolRecipe::HELD2>;
template class WfmPoolCase<1, WfmPoolRecipe::FM2>;
template class WfmPoolCase<2, WfmPoolRecipe::FM2>;
template class WfmPoolCase<4, WfmPoolRecipe::FM2>;
template class WfmPoolCase<1, WfmPoolRecipe::FM3>;
template class WfmPoolCase<2, WfmPoolRecipe::FM3>;
template class WfmPoolCase<4, WfmPoolRecipe::FM3>;
template class WfmPoolCase<1, WfmPoolRecipe::MOVING3>;
template class WfmPoolCase<2, WfmPoolRecipe::MOVING3>;
template class WfmPoolCase<4, WfmPoolRecipe::MOVING3>;

dsp::f32 wfm_case_peak(const Case& c) {
	switch (c.lanes) {
	case 1:
		return static_cast<const WfmCase<1>*>(c.context)->peak();
	case 2:
		return static_cast<const WfmCase<2>*>(c.context)->peak();
	default:
		return static_cast<const WfmCase<4>*>(c.context)->peak();
	}
}

namespace {
/// @brief The WFM tone chain's one-part pool forced to @p kLook (LookAheadMonoCase<Wfm>).
template <instruments::modern::audio::pool::LookAhead kLook>
using WfmTonePool =
    instruments::modern::audio::pool::OwnedPool<instruments::modern::audio::pool::WfmToneChain, 1, kMaxBlock,
	                                            instruments::modern::audio::pool::NoPartState, kLook>;

/// @brief A WFM tone pool on the app's heap: one at a time, freed when the next is made.
template <instruments::modern::audio::pool::LookAhead kLook>
WfmTonePool<kLook>* wfm_tone_pool = nullptr;

/// One part's block values: wfm_pool_controls' operators, the tone blocks on SvfAmp with the SVF as wfm_pool_controls
/// sets it (cutoff 0.2, Q 0.8) and the amplifier at 0.5.
template <class Pool>
void wfm_tone_controls(const typename Pool::Part& part, typename Pool::Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	std::get<0>(blocks) = wfm_stage_block(part.on);
	instruments::modern::audio::pool::tone_blocks<dsp::f32>(
	    {.cutoff_hz = 0.2f * kSampleRate,
		 .q = 0.8f,
		 .shaper_amount = 0.f,
		 .level = 0.5f,
		 .colour = 1.f,
		 .decay = 1.f,
		 .pitch = 0.f},
	    kSampleRate, instruments::modern::audio::pool::FilterAmpPath::SvfAmp, std::get<1>(blocks), std::get<2>(blocks));
	std::get<2>(blocks).gain = 0.5f;
}

template <instruments::modern::audio::pool::LookAhead kLook>
void setup_wfm_tone(std::size_t n) {
	release_wfm_tone_pools();
	dsp::fp::build_saw_bands();
	wfm_pool_shared = instruments::modern::audio::pool::wfm_shared_for(pool_sound(WfmPoolRecipe::BASE));
	void* memory = memory::alloc_fast(sizeof(WfmTonePool<kLook>), alignof(WfmTonePool<kLook>));
	deluge::contract::audit(memory != nullptr, "the bench image's heap holds the pool"_f);
	auto& pool = *std::construct_at(static_cast<WfmTonePool<kLook>*>(memory));
	wfm_tone_pool<kLook> = &pool;
	pool.set_shared({wfm_pool_shared,
	                 instruments::modern::audio::pool::ShaperStage::Shared{
	                     .kind = instruments::modern::audio::pool::ShaperKind::None},
	                 instruments::modern::audio::pool::FilterAmpStage::Shared{
	                     .path = instruments::modern::audio::pool::FilterAmpPath::SvfAmp}});
	pool.set_settings({instruments::modern::audio::pool::NoSettings{}, instruments::modern::audio::pool::NoSettings{},
	                   instruments::modern::audio::pool::FilterAmpStage::SettingsT{
	                       .program = dsp::fp::Envelope::coefficients({.program = float_voice_program(0)})}});
	pool.set_fade_samples(static_cast<dsp::f32>(n));
	std::ignore = pool.note_on({.note = 60.f}, 1);
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	for (std::size_t done = 0; done < kSustainSamples; done += n) {
		pool.render(n, wfm_tone_controls<WfmTonePool<kLook>>);
	}
}
} // namespace

void release_wfm_tone_pools() {
	using instruments::modern::audio::pool::LookAhead;
	const auto free = []<LookAhead L>() {
		if (wfm_tone_pool<L> != nullptr) {
			std::destroy_at(wfm_tone_pool<L>);
			memory::dealloc(wfm_tone_pool<L>);
			wfm_tone_pool<L> = nullptr;
		}
	};
	free.template operator()<LookAhead::Off>();
	free.template operator()<LookAhead::On>();
}

void wfm_tone_setup(std::size_t n, instruments::modern::audio::pool::LookAhead look) {
	if (look == instruments::modern::audio::pool::LookAhead::On) {
		setup_wfm_tone<instruments::modern::audio::pool::LookAhead::On>(n);
	}
	else {
		setup_wfm_tone<instruments::modern::audio::pool::LookAhead::Off>(n);
	}
}

void wfm_tone_render(std::size_t n, instruments::modern::audio::pool::LookAhead look) {
	if (look == instruments::modern::audio::pool::LookAhead::On) {
		wfm_tone_pool<instruments::modern::audio::pool::LookAhead::On>->render(
		    n, wfm_tone_controls<WfmTonePool<instruments::modern::audio::pool::LookAhead::On>>);
	}
	else {
		wfm_tone_pool<instruments::modern::audio::pool::LookAhead::Off>->render(
		    n, wfm_tone_controls<WfmTonePool<instruments::modern::audio::pool::LookAhead::Off>>);
	}
}

} // namespace deluge::bench
