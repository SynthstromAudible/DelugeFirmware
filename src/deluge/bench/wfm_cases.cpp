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
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"
#include "synth/pool/wfm_voice.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>

namespace deluge::bench {

namespace {

namespace wt = dsp::fp::wavetable;
using synth::fp::kWfmOps;
using synth::fp::WfmShape;
using synth::fp::WfmSound;
using synth::fp::WfmStage;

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
		s.ops[static_cast<std::size_t>(k)].shape = WfmShape::WAVETABLE;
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
[[nodiscard]] synth::fp::WfmPartControlsT<V> controls() {
	constexpr std::array<dsp::f32, kWfmOps> kRatio{1.f, 2.f, 3.f, 0.5f, 1.5f, 5.f};
	synth::fp::WfmPartControlsT<V> c;
	for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
		const dsp::f32 note = (110.f * std::pow(1.5f, static_cast<dsp::f32>(l))) / kSampleRate;
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			dsp::fp::put_lane(c.op[k].frequency, l, note * kRatio[k]);
			dsp::fp::put_lane(c.op[k].position, l, 0.35f + (0.15f * static_cast<dsp::f32>(l)));
			dsp::fp::put_lane(c.op[k].out, l, 0.4f);
			dsp::fp::put_lane(c.op[k].mod, l, 0.7f);
			dsp::fp::put_lane(c.op[k].attack, l, 10.f);
			dsp::fp::put_lane(c.op[k].decay, l, 1000.f);
			dsp::fp::put_lane(c.op[k].sustain, l, 0.7f);
			dsp::fp::put_lane(c.op[k].release, l, 1000.f);
			for (std::size_t i = 0; i < kWfmOps; ++i) {
				dsp::fp::put_lane(c.phase_depth[k][i], l, 0.5f);
				dsp::fp::put_lane(c.position_depth[k][i], l, 0.5f);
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
	r.shared = synth::fp::wfm_shared_for(recipe_sound(config_.recipe), config_.schedule);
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
			const dsp::f32 x = std::fabs(dsp::fp::lane_of(r.io[i], l));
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

} // namespace deluge::bench
