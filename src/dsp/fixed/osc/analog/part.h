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
#include "dsp/fixed/osc/analog/core.h"
#include "dsp/fixed/osc/analog/models.h"
#include "dsp/fixed/osc/analog/state.h"
#include <array>
#include <cstdint>

/// @file
/// @brief One unison part of the engine: two pairs, each an oscillator and its own warper.
///
/// Warper 1 warps oscillator 1 and warper 2 oscillator 2, and nothing crosses between the pairs: each renders on its
/// own, straight into the part's output. Everything is one sample late (see driver.h), the warpers included, so they
/// stay in step with what they warp.
namespace deluge::dsp::fixed::analog {

/// An oscillator for a block. No defaults, so making one costs nothing beyond what the caller fills in: fill in every
/// field (designated initialisers make that easy)
struct OscillatorSetup {
	Model model;
	/// Its phase increment, UQ32, below 2^31: the pitch heard, and what its warper's own pitch is worked out from.
	/// (Under sync it's the warper, the master, that plays at it: SyncWarp)
	uint32_t increment;
	BlockParams params;
	/// Its level in the output, ramped across the block: the output gets its wave (full scale ±1) times this, in Q31
	/// units. One at 0 all block isn't rendered at all
	BlockParams::Ramp gain;
	/// Whether to band limit it. The caller can skip it where aliasing can't be heard (low notes) or when the CPU is
	/// short, as the subtractive mode's oscillators do
	bool band_limit;
	UnitState* state; ///< Null to leave it out
};

/// An oscillator's warper for a block. No defaults, as OscillatorSetup; value-initialised (`{}`) it's off
struct WarperSetup {
	WarpType type;
	/// Its pitch as a ratio of its oscillator's (1 the same, 2 an octave up), ramped across the block. A warp takes it
	/// at the block's start
	BlockParams::Ramp ratio;
	/// What its warp's core takes, as an oscillator's core does: timbre, colour and shape, each meaning what its warp
	/// says (warps/). Only phase distortion reads the timbre
	BlockParams params;
	UnitState* state; ///< Null to leave it out
};

/// Whether render_part() adds to its output or overwrites it
enum class Output : uint8_t {
	REPLACE,
	ADD,
};

/// The part's working memory for a block (about 1 KB): the caller keeps one, in fast RAM, for every part. The pairs
/// render one after the other, so they share it
struct Scratch {
	alignas(16) std::array<uint32_t, kMaxBlock> offsets;  ///< An FM warper's phase offsets for its oscillator
	alignas(16) std::array<float, kMaxBlock> multipliers; ///< A ring warper's multipliers for its oscillator's output
};

/// Render one unison part's block: both oscillators at their gains, each warped by its own warper, summed into @p out
/// @param oscillators Each oscillator, null if it's silent this block
/// @param warpers Each oscillator's warper. One whose oscillator is silent still moves on, unheard
/// @param out Q31, its length the block's (kMaxBlock at most). Its storage must have room for that rounded up to 4:
/// the last vector is written whole (past the block with whatever's there)
/// @param output Whether to add to @p out or overwrite it
void render_part(const std::array<const OscillatorSetup*, 2>& oscillators, const std::array<WarperSetup, 2>& warpers,
                 Buffer out, Output output, Scratch& scratch);

} // namespace deluge::dsp::fixed::analog
