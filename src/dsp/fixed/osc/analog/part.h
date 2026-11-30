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

#include "dsp/core/types.h"
#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/rows.h"
#include <array>
#include <cstdint>

/// @file
/// @brief One unison part of the engine: two oscillators and two warpers, rendered in a fixed order.
///
/// Warper 2 renders first, then warper 1, then oscillator 2, then oscillator 1, each over its whole block, reading the
/// effects the ones before it left. Warper 2 can warp warper 1 or either oscillator; warper 1 either oscillator.
/// Everything is one sample late (see driver.h), the warpers included, so they stay in step with what they warp.
namespace deluge::dsp::fixed::analog {

/// What a warper warps
enum class Target : uint8_t {
	OSC1,
	OSC2,
	WARP1, ///< Warper 2 only
};

/// An oscillator for a block
struct OscillatorSetup {
	Model model = Model::SAW;
	uint32_t increment = 0; ///< Its phase increment, UQ32
	BlockParams params{};
	BlockParams::Ramp feedback{}; ///< Its output fed back into its phase, in cycles per unit of output (as render_unit)
	UnitState* state = nullptr;
};

/// A warper for a block. Its pitch comes from its target's
struct WarperSetup {
	WarpType type = WarpType::OFF;
	Target target = Target::OSC1;
	BlockParams params{};
	FeedbackPath feedback_path = FeedbackPath::EXACT; ///< How its base shape's feedback is worked out
	UnitState* state = nullptr;
};

/// The part's working memory for a block. Big (about 3 KB): the caller keeps one, in fast RAM, for every part
struct Scratch {
	/// A unit's working block: its held sample, then the block (see render_unit)
	using Work = std::array<float, kMaxBlock + 4>;
	alignas(16) std::array<Work, 2> warpers;                            ///< Each warper's rendered block
	alignas(16) Work oscillator;                                        ///< An oscillator's block, before Q31
	alignas(16) std::array<uint32_t, kMaxBlock> phases;                 ///< A warped unit's read phases
	alignas(16) std::array<std::array<uint32_t, kMaxBlock>, 3> offsets; ///< Phase offsets, per Target
};

/// Render one unison part's block
/// @param out Each oscillator's block, Q31 at the standard level (full scale ±2^30), its length the block's
void render_part(const std::array<OscillatorSetup, 2>& oscillators, const std::array<WarperSetup, 2>& warpers,
                 bool band_limit, const std::array<Buffer, 2>& out, Scratch& scratch);

} // namespace deluge::dsp::fixed::analog
