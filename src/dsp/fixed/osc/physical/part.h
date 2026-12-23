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
/// @brief One unison part of the physical engine: two sources, each an exciter and a resonator, the exciters driving
/// the resonators as the part's routing has them (Routing).
///
/// Set up as the virtual analog engine is (analog/part.h): the oscillator type pad picks a source's exciter, the
/// warper type pad its resonator, and they take the paired-source parameter endpoints. An exciter is
/// worked out into a scratch block, which the loops of the resonators it feeds then read; a strike or pluck is over in
/// milliseconds, and from then the resonator runs alone. A resonator that has died away with nothing coming in is
/// skipped.
namespace deluge::dsp::fixed::physical {

using analog::kMaxBlock;
using analog::Output;

/// A physical source uses only the current parameter values, not the virtual analog ramps.
struct SourceParams {
	float timbre;
	float colour;
	float shape;
};

/// Which exciters feed which resonators. The home exciter of resonator m is exciter m: its strike position is the
/// resonator's, whichever exciters feed it
enum class Routing : uint8_t {
	PAIRS, ///< Each exciter into its own resonator
	/// Resonator 1 sounding through resonator 2: both exciters into resonator 1, as Parallel feeds it, and its own
	/// samples, before its level, into resonator 2, struck nowhere along it. Each is heard at its level. With one
	/// resonator OFF only the other is heard, fed as Parallel feeds it; with both OFF, the exciters as they are
	CHAIN,
	/// Both exciters into both resonators, each at its own scale for each resonator. An OFF resonator passes only its
	/// own exciter out, as in Pairs
	PARALLEL,
};

/// A source for a block. No defaults: fill in every field
struct SourceSetup {
	Exciter exciter;
	/// The exciter is part of this note (its osc is active). It runs only while this is set, its gain isn't 0 and, for
	/// a strike or a pluck, it isn't over. A setup without it, but with a state and an increment, is its resonator
	/// alone, which other exciters can feed
	bool exciter_on;
	Resonator resonator;
	/// The note's phase increment, UQ32, below 2^31. An exciter times itself by it, a resonator tunes to it
	uint32_t increment;
	/// The exciter's timbre and colour, −1 to 1, and its shape, 0 to 1: where it strikes or plucks its resonator (0
	/// off, 1 the middle)
	SourceParams exciter_params;
	/// The resonator's pitch as a ratio of the note's (1 the same, 2 an octave up), as analog::WarperSetup::ratio
	float ratio;
	/// The resonator's timbre, colour and shape. Timbre is its modulator's pulse width: no resonator reads it yet.
	/// Colour is its damping, 0 to 1: a string's darker as it's damped. Shape is a string's stiffness
	/// (string.h's string_stiffness()), less as what comes in goes on (state.h's InputTrack), or a modal one's
	/// structure, 0 to 1
	SourceParams resonator_params;
	/// The resonator's output level, 0 to 1, at the block's end. It steps there from the last block's, four samples at
	/// a time (common.h's OutputLevel). Its peak and its quiet are measured before it's scaled, so at 0 it rings on
	/// unheard. An exciter with no resonator isn't scaled
	float level;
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

/// The part's working memory for a block: the caller keeps one, in fast RAM, for every part. Each exciter is rendered
/// into the block of its number; the third is where a resonator's input is summed when it can't be summed in place.
/// In Chain, the second then carries resonator 1's output on to resonator 2
struct Scratch {
	alignas(16) std::array<std::array<float, kMaxBlock>, 3> blocks;
};

/// Render one unison part's block: both sources summed into @p out
/// @param sources Each source, null if it's left out
/// @param routing Which exciters feed which resonators
/// @param out Q31, its length the block's (kMaxBlock at most). Its storage must have room for that rounded up to 8
/// @param output Whether to add to @p out or overwrite it
void render_part(const std::array<const SourceSetup*, 2>& sources, Routing routing, Buffer out, Output output,
                 Scratch& scratch);

#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
namespace testing {
struct CoefficientCacheStats {
	uint32_t string_recomputes;
	uint32_t string_hits;
	uint32_t modal_recurrence_recomputes;
	uint32_t modal_recurrence_hits;
	uint32_t modal_ratio_recomputes;
	uint32_t modal_weight_recomputes;
	uint32_t modal_weight_hits;
};
void reset_coefficient_cache_stats();
CoefficientCacheStats coefficient_cache_stats();
} // namespace testing
#endif

} // namespace deluge::dsp::fixed::physical
