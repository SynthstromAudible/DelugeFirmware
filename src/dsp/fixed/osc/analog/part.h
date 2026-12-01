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

/// An oscillator for a block. No defaults, so making one costs nothing beyond what the caller fills in: fill in every
/// field (designated initialisers make that easy)
struct OscillatorSetup {
	Model model;
	uint32_t increment; ///< Its phase increment, UQ32
	BlockParams params;
	BlockParams::Ramp feedback; ///< Its output fed back into its phase, in cycles per unit of output (as render_unit)
	/// Its level in the output, ramped across the block: the output gets its wave (full scale ±1) times this, in Q31
	/// units. One at 0 all block isn't rendered at all
	BlockParams::Ramp gain;
	/// Whether to band limit it. The caller can skip it where aliasing can't be heard (low notes) or when the CPU is
	/// short, as the subtractive mode's oscillators do
	bool band_limit;
	UnitState* state; ///< Null to leave it out
};

/// A warper for a block. Its pitch comes from its target's. No defaults, as OscillatorSetup; value-initialised (`{}`)
/// it's off
struct WarperSetup {
	WarpType type;
	Target target;
	BlockParams params;
	FeedbackPath feedback_path; ///< How its base shape's feedback is worked out
	UnitState* state;
};

/// Whether render_part() adds to its output or overwrites it
enum class Output : uint8_t {
	REPLACE,
	ADD,
};

/// The part's working memory for a block. Big (about 4 KB): the caller keeps one, in fast RAM, for every part
struct Scratch {
	/// A unit's working block: its held sample, then the block (see render_unit)
	using Work = std::array<float, kMaxBlock + 4>;
	alignas(16) std::array<Work, 2> warpers;                             ///< Each warper's rendered block
	alignas(16) std::array<Work, 2> oscillators;                         ///< Each oscillator's block, before the mix
	alignas(16) std::array<uint32_t, kMaxBlock> phases;                  ///< A warped unit's read phases
	alignas(16) std::array<std::array<uint32_t, kMaxBlock>, 3> offsets;  ///< Phase offsets, per Target
	std::array<std::array<Reset, kMaxResets>, 3> resets;                 ///< Syncs' restarts, per Target
	alignas(16) std::array<std::array<float, kMaxBlock>, 3> multipliers; ///< Rings' output multipliers, per Target
};

namespace testing {
/// Whether render_part() renders a warper in its target's own pass where it can (fused, part.cpp). Only a test turns it
/// off, to check the fused paths against the ones they stand in for (tests/spec/va_fusion_spec.cpp)
inline bool fuse_warpers = true;
} // namespace testing

/// Render one unison part's block: both oscillators at their gains, summed into @p out
/// @param oscillators Each oscillator, null if it's silent this block
/// @param band_limit Whether to band limit the warpers (each oscillator says for itself)
/// @param out Q31, its length the block's. Its storage must have room for that rounded up to 4: the last vector is
/// written whole (past the block with whatever's there)
/// @param output Whether to add to @p out or overwrite it
void render_part(const std::array<const OscillatorSetup*, 2>& oscillators, const std::array<WarperSetup, 2>& warpers,
                 bool band_limit, Buffer out, Output output, Scratch& scratch);

} // namespace deluge::dsp::fixed::analog
