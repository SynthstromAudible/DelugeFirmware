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
#include "dsp/fixed/osc/analog/part.h"
#include "dsp/fixed/osc/physical/exciter.h"
#include "dsp/fixed/osc/physical/state.h"
#include <array>
#include <cstdint>

/// @file
/// @brief One unison part of the physical engine: two sources, each an exciter driving a resonator of its own.
///
/// Set up as the complex engine is (analog/part.h): the oscillator type pad picks a source's exciter, the warper type
/// pad its resonator, and they take the paired-source parameter endpoints. An exciter is
/// worked out into a scratch block, which its resonator's loop then reads; a strike or pluck is over in milliseconds,
/// and from then the resonator runs alone. A resonator that has died away with nothing coming in is skipped.
namespace deluge::dsp::fixed::physical {

using analog::kMaxBlock;
using analog::Output;

/// A physical source uses only the current parameter values, not the virtual-analog ramps.
struct SourceParams {
	float timbre;
	float colour;
	float shape;
};

/// A source for a block. No defaults: fill in every field
struct SourceSetup {
	Exciter exciter;
	Resonator resonator;
	/// The note's phase increment, UQ32, below 2^31. An exciter times itself by it, a resonator tunes to it
	uint32_t increment;
	/// The exciter's timbre and colour, −1 to 1, and its shape, 0 to 1: where it strikes or plucks its resonator (0
	/// off, 1 the middle)
	SourceParams exciter_params;
	/// The resonator's timbre (its pitch as a ratio of the note's), colour (damping, 0 to 1) and shape (tone or
	/// structure, 0 to 1)
	SourceParams resonator_params;
	/// The exciter's level in Q31 units (as analog::OscillatorSetup::gain), its start and end averaged for the block: a
	/// resonator carries on ringing after it's gone to 0
	analog::BlockParams::Ramp gain;
	SourceState* state; ///< Null to leave it out
	/// Its string's delay line (kStringFront floats into its kStringStorage). Null if it hasn't one, and then a
	/// string isn't heard
	float* line;
};

// Loops run eight samples at a time, the last eight written whole: a full block must be whole eights
static_assert(kMaxBlock % 8 == 0);

/// The part's working memory for a block: the caller keeps one, in fast RAM, for every part
struct Scratch {
	alignas(16) std::array<float, kMaxBlock> excitation;
};

/// Render one unison part's block: both sources summed into @p out
/// @param sources Each source, null if it's left out
/// @param out Q31, its length the block's (kMaxBlock at most). Its storage must have room for that rounded up to 8
/// @param output Whether to add to @p out or overwrite it
void render_part(const std::array<const SourceSetup*, 2>& sources, Buffer out, Output output, Scratch& scratch);

/// Whether a voice renders its parts through the limited render_part() (voice_physical.cpp)
inline constexpr bool kLimitParts = true;

/// How much the limited render_part() turns a part up. A struck or plucked note falls away from its attack, so at the
/// same gain it sounds far quieter than a held waveform: turned up, its attack is held down by the limiter instead
inline constexpr float kMakeup = 2.f;
/// The most the limited render_part() lets a part come out at, as a multiple of its sources' summed gain: what a
/// full-scale waveform at that gain peaks at
inline constexpr float kCeiling = 1.f;
/// How long the limiter takes to let go after holding an attack down, in samples (20 ms): its time constant
inline constexpr float kLimiterRelease = 882.f;

/// render_part(), overwriting @p out, turned up by kMakeup and held under its ceiling (LimiterState): a block that
/// would go over it turned down whole, and let back up over kLimiterRelease. A block that can't reach it is left as
/// it is, so a part ringing quietly costs nothing more
void render_part(const std::array<const SourceSetup*, 2>& sources, Buffer out, Scratch& scratch, LimiterState& limiter);

#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
namespace testing {
struct CoefficientCacheStats {
	uint32_t stringRecomputes;
	uint32_t stringHits;
	uint32_t modalRecurrenceRecomputes;
	uint32_t modalRecurrenceHits;
	uint32_t modalWeightRecomputes;
	uint32_t modalWeightHits;
};
void resetCoefficientCacheStats();
CoefficientCacheStats coefficientCacheStats();
} // namespace testing
#endif

} // namespace deluge::dsp::fixed::physical
