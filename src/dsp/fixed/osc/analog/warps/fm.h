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

#include "dsp/fixed/osc/analog/cores/sine.h"
#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/warp.h"
#include <algorithm>
#include <argon.hpp>
#include <cmath>
#include <cstdint>

namespace deluge::dsp::fixed::analog {

/// FM: a sine at a ratio of its oscillator's pitch, phase modulating its oscillator.
///
/// - Its ratio (WarperSetup::ratio) is its pitch (1 is the oscillator's pitch, 2 an octave up, 1.5 a fifth...): the
/// modulator's ratio
///   setting times its pitch adjust (voice_virtual_analog.cpp).
/// - Colour is the depth, ramped across the block: |colour| · kMaxDepth cycles of phase swing at full scale (and on
///   past it, to kMaxCycles, as the FM mode's levels go).
/// - Shape is the sine's own feedback, β = |shape| (FeedbackSineCore): from the plain sine at 0 toward a saw at 1.
struct FmWarp {
	using Core = FeedbackSineCore; ///< The warper's wave

	/// The phase swing at full depth, in cycles: ±2 cycles is a modulation index of about 12.6
	static constexpr float kMaxDepth = 2.f;

	/// The warper's increment: a ratio of its oscillator's own (@p pitch), so the ratio holds whatever the oscillator's
	/// transpose
	static uint32_t increment(uint32_t pitch, const BlockParams::Ramp& ratio) {
		return ratio_increment(pitch, ratio.start);
	}

	/// Renders the sine (@p state, at @p increment) over an @p n sample block straight into @p offsets, the phase
	/// offsets it makes in its oscillator (room for n rounded up to 4), which the oscillator's own pass then reads
	/// (StoredOffsets). The sine itself is never stored. A loop of its own rather than one with the oscillator's: both
	/// cores in one loop need more than NEON's 16 registers, and the spills cost more than the offsets' store and load
	/// (llvm-mca, per 8 samples: a saw about 210 cycles against 290, a sine 275 against 345). One sample late, as
	/// every unit.
	/// @param coeffs Core::coeffs() of the warper's params, which the caller also has slew() read
	/// @param depth_start depths(params)' lane 0, and @p depth_end its lane 1. Worked out by the caller, and passed as
	/// floats: worked out here, or passed as the vector, GCC orders this loop's multiplies differently, which costs it
	/// about 20 cycles per 8 samples (llvm-mca)
	/// @param per_n 1 / @p n
	[[gnu::noinline]] static void render(const Core::Coeffs& coeffs, float depth_start, float depth_end,
	                                     uint32_t increment, int32_t n, float per_n, UnitState& state,
	                                     uint32_t* offsets) {
		// The depth across the block, in cycles of swing per unit of sine: colour's ramp
		StreamedRamp depth{depth_start, depth_end, per_n};
		PlainRamp ramp;
		state.held = stream_unit<Core>(coeffs, n, increment, ramp, state, [&]<class V>(int32_t i, V samples) {
			phase_of(samples * depth.template next<V>()).StoreTo(offsets + i);
		});
	}

	/// The most the offsets change from one sample to the next, UQ32, rounded up, for band limiting an oscillator that
	/// reads them (band_limit_smooth()): depth · the sine moves at most depth · 2π · its steepest
	/// (FeedbackSineCore::steepest(): 1 for the plain sine, more fed back) · its step, plus the depth's own ramp, plus
	/// rounding (the sine's polynomial is never steeper than the sine itself) and phase_of()'s. Saturates past half a
	/// cycle (then every step is tested)
	static uint32_t slew(const BlockParams& params, const Core::Coeffs& coeffs, uint32_t increment, float per_n) {
		const Argon<float> ends = depths(params);
		const float depth = scalar_lane<0>(ends.GetLow().PairwiseMax(ends.GetLow()));
		const float sine_step = static_cast<float>(increment) * 0x1p-32f * 6.2831853f * Core::steepest(coeffs) * 1.01f;
		const float change = std::abs(scalar_lane<1>(ends) - scalar_lane<0>(ends));
		const float cycles = (depth * (sine_step + 2e-6f)) + (change * per_n * 1.01f) + 0x1p-24f;
		// (Capped and converted in NEON: std::min would wait on the VFP's flags)
		ArgonHalf<uint32_t> swing = // (not const: GetLane() needs it so)
		    ArgonHalf<float>{cycles * 0x1p32f}.Min(ArgonHalf<float>{0x1p31f}).ConvertTo<uint32_t>();
		return swing.GetLane<0>() + 2u;
	}

	/// The depth at the block's start and its end (lanes 0 and 1), in cycles of swing per unit of sine: |colour| ·
	/// kMaxDepth, to kMaxCycles. As a vector, as std::min would wait on the VFP's flags (vmrs), which holds the A9 up.
	/// (Loaded with the shape after it, which the other lanes take and nothing reads)
	static Argon<float> depths(const BlockParams& params) {
		return (Argon<float>::Load(&params.colour.start).Absolute() * kMaxDepth).Min(Argon<float>{kMaxCycles});
	}

private:
	/// The most phase swing, in cycles: more than the FM mode's modulators reach, and short of phase_of()'s ±64
	static constexpr float kMaxCycles = 63.f;

	/// A phase offset of @p cycles, UQ32: whole cycles wrap away. |cycles| below 64 (kMaxCycles): converted with 25
	/// fractional bits so it can't saturate, then shifted up to 32, the whole cycles falling off the top. 2^-25 of a
	/// cycle is finer than a float near 64 holds anyway
	template <class V>
	[[gnu::always_inline]] static UintOf<V> phase_of(V cycles) {
		static_assert(kMaxCycles < 64.f, "phase_of converts with 25 fractional bits: ±64 cycles at most");
		return cycles.template ConvertTo<int32_t, 25>().template As<uint32_t>().template ShiftLeft<7>();
	}
};

} // namespace deluge::dsp::fixed::analog
