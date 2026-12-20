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

#include "dsp/fixed/osc/analog/part.h"
#include "model/voice/virtual_analog_controls.h"
#include <argon.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief A virtual analog voice's params into the engine's setups for a block, four at a time.
///
/// Every voice does this every block for all four units, so it's written as a few vectors with no branches on what's
/// in use: a param's final values for both units of a kind sit side by side (PatchedParam's order), so they load,
/// convert, scale and store as one. Reading only what was in use, a float at a time, cost several times as much as
/// reading everything this way. Apart from the voice so that it can be checked on its own
/// (tests/spec/va_glue_spec.cpp).
namespace virtual_analog_setup {
using deluge::dsp::fixed::analog::BlockParams;
using deluge::dsp::fixed::analog::OscillatorSetup;
using deluge::dsp::fixed::analog::WarperSetup;

// A ramp is stored as the two lanes of half a vector, its start then its end
static_assert(sizeof(BlockParams::Ramp) == 2 * sizeof(float) && offsetof(BlockParams::Ramp, end) == sizeof(float));

/// A shape param's final value (an oscillator's or a modulator's feedback, linear params) at its menu's top: twice
/// the neutral value
inline constexpr float kFullShape = 2.f * 5931642.f;
/// What a shape param's final value is multiplied by, to go 0 to 1 across its menu
inline constexpr float kShapeScale = 1.f / kFullShape;

/// A modulator level param's final value at its menu's top (50). A volume param's: (level / 25)² · 2^25, the square
/// worked out in integers (getFinalParameterValueVolume()), which leaves it 12288 short of 2^27
inline constexpr float kFullLevel = 134205440.f;

/// What a modulator level param's final value is multiplied by for its warper's colour, by the warp it's set to:
/// - FM (and sync, which doesn't read it): the FM mode's modulator swings the phase ±level / 2^25 cycles, and colour
///   is that over FmWarp::kMaxDepth, so 0 to 2 across the menu, the same swing as that mode's
/// - ring: colour is the depth, which RingWarp takes no further than 1: 0 to 1 across the menu, the same square law,
///   full exactly at its top, and past it (patched there) still full
constexpr float warperLevelScale(AnalogWarpType type) {
	return type == AnalogWarpType::RING ? 1.f / kFullLevel : 0x1p-26f;
}

/// Where a voice's final values of the params the engine reads are. Each is the first of a run: one for each unit, and
/// for `oscillators` and `shapes` two params' runs, one after the other
struct ParamRows {
	const int32_t* oscillators;   ///< Osc 1's pulse width, osc 2's, osc 1's wave index, osc 2's
	const int32_t* shapes;        ///< Modulator 1's feedback, modulator 2's, carrier 1's, carrier 2's
	const int32_t* warperPitches; ///< Modulator 1's pitch adjust, modulator 2's
	const int32_t* warperLevels;  ///< Modulator 1's volume, modulator 2's
	const int32_t* warperTimbres; ///< Modulator 1's pulse width, modulator 2's
};

/// @p pairs, two ramps as (start, end, start, end), into @p first and @p second
[[gnu::always_inline]] inline void storeRamps(Argon<float> pairs, BlockParams::Ramp& first, BlockParams::Ramp& second) {
	pairs.GetLow().StoreTo(&first.start);
	pairs.GetHigh().StoreTo(&second.start);
}

/// Every unit's params for a block into @p oscillators and @p warpers, each ramped from where the last block left it
/// (@p last, which is then moved on to this block's) to where @p values has it now. With @p first, a voice's first
/// block, they start where they end.
///
/// All of them, whatever's in use: a unit that comes into use then ramps from what its params were the block before,
/// with nothing to keep about which were read when.
[[gnu::always_inline]] inline void rampParams(const ParamRows& values, const VirtualAnalogBlock& block,
                                              VirtualAnalogControls& last, bool first,
                                              std::array<OscillatorSetup, 2>& oscillators,
                                              std::array<WarperSetup, 2>& warpers) {
	// Each row as (unit 1's start, its end, unit 2's start, its end) for the row's first param, and the same for its
	// second
	const auto ramps = [first](std::array<float, 4>& row, Argon<float> now) __attribute__((always_inline)) {
		const Argon<float> from = first ? now : Argon<float>::Load(row.data());
		now.StoreTo(row.data());
		return from.ZipWith(now);
	};

	// Pulse width's and wave index's final values are hybrid params', ±2^30 at their menus' ends. In this mode their
	// menus are the bipolar timbre and colour (osc::PulseWidth, osc::source::WaveIndex), so −1 to 1 with 0 in the
	// middle: where a pulse width or wave index of 0, the usual, lands. (A sine's colour menu is the upper half, so 0
	// to 1: SineCore takes what's below as 0)
	const Argon<float> oscillatorsNow = Argon<int32_t>::Load(values.oscillators).ConvertTo<float, 30>();
	const auto oscillatorRamps = ramps(last.oscillators, oscillatorsNow);
	storeRamps(oscillatorRamps[0], oscillators[0].params.timbre, oscillators[1].params.timbre);
	storeRamps(oscillatorRamps[1], oscillators[0].params.colour, oscillators[1].params.colour);

	// A shape goes 0 to 1 across its menu, and no further however it's patched (the block's scales have 0 for an
	// oscillator whose core doesn't use its shape)
	const Argon<float> shapesNow =
	    (Argon<int32_t>::Load(values.shapes).ConvertTo<float>() * Argon<float>::Load(block.shapeScales.data()))
	        .Min(Argon<float>{1.f});
	const auto shapeRamps = ramps(last.shapes, shapesNow);
	storeRamps(shapeRamps[0], warpers[0].params.shape, warpers[1].params.shape);
	storeRamps(shapeRamps[1], oscillators[0].params.shape, oscillators[1].params.shape);

	// A warper's ratio is its ratio setting times its pitch's patching (a factor, 2^24 for none), and its colour its
	// level (warperLevelScale()). Both are in the block's scales
	const Argon<int32_t> warperValues{ArgonHalf<int32_t>::Load(values.warperPitches),
	                                  ArgonHalf<int32_t>::Load(values.warperLevels)};
	const Argon<float> warpersNow = warperValues.ConvertTo<float>() * Argon<float>::Load(block.warperScales.data());
	const auto warperRamps = ramps(last.warpers, warpersNow);
	storeRamps(warperRamps[0], warpers[0].ratio, warpers[1].ratio);
	storeRamps(warperRamps[1], warpers[0].params.colour, warpers[1].params.colour);

	// A warper's own timbre is its modulator's pulse width, as an oscillator's is its own pulse width: a hybrid param,
	// so −1 to 1 across its bipolar menu (modulator::PulseWidth). Two to a half vector: (warper 1's start, warper 2's,
	// warper 1's end, warper 2's) zipped with its halves swapped round
	const ArgonHalf<float> timbresNow = ArgonHalf<int32_t>::Load(values.warperTimbres).ConvertTo<float, 30>();
	const ArgonHalf<float> timbresFrom = first ? timbresNow : ArgonHalf<float>::Load(last.timbres.data());
	timbresNow.StoreTo(last.timbres.data());
	const Argon<float> timbres{timbresFrom, timbresNow};
	const Argon<float> timbreEnds{timbresNow, timbresFrom};
	storeRamps(timbres.ZipWith(timbreEnds)[0], warpers[0].params.timbre, warpers[1].params.timbre);
}

/// Both oscillators' gains for a block into @p oscillators, ramped from the sources' amplitudes at its start (@p from)
/// to those at its end (@p to). An amplitude is the gain the engine mixes at doubled: a wave at full scale (±1) comes
/// out at half the amplitude, the level the subtractive mode's saw has
[[gnu::always_inline]] inline void rampGains(const int32_t* from, const int32_t* to,
                                             std::array<OscillatorSetup, 2>& oscillators) {
	// Halved as they're converted (one fraction bit): source 1's start, source 2's, source 1's end, source 2's
	const Argon<float> gains =
	    Argon<int32_t>{ArgonHalf<int32_t>::Load(from), ArgonHalf<int32_t>::Load(to)}.ConvertTo<float, 1>();
	const Argon<float> ends{gains.GetHigh(), gains.GetLow()}; // each end in its start's lane
	storeRamps(gains.ZipWith(ends)[0], oscillators[0].gain, oscillators[1].gain);
}

} // namespace virtual_analog_setup
