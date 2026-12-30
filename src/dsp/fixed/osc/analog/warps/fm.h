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
#include <argon.hpp>
#include <cstdint>

namespace deluge::dsp::fixed::analog {

/// FM: a sine at a ratio of its oscillator's pitch, phase modulating its oscillator.
///
/// - Its ratio (WarperSetup::ratio) is its pitch (1 is the oscillator's pitch, 2 an octave up, 1.5 a fifth...): the
///   modulator's ratio setting times its pitch adjust (voice_virtual_analog.cpp).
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

	/// Renders the sine (@p state, at @p increment) over an @p n sample block into @p offsets, the phase offsets it
	/// makes in its oscillator (room for n rounded up to 4), which the oscillator's own pass then reads
	/// (StoredOffsets or RecordedOffsets). One sample late, as every unit.
	/// @param per_n 1 / @p n
	[[gnu::noinline]] static void render(const BlockParams& params, uint32_t increment, int32_t n, float per_n,
	                                     UnitState& state, uint32_t* offsets) {
		const Core::Coeffs coeffs = Core::coeffs(params);
		// The depth across the block, in cycles of swing per unit of sine: colour's ramp
		StreamedRamp depth{depths(params), per_n};
		PlainRamp ramp;
		state.held = stream_unit<Core>(coeffs, n, increment, ramp, state,
		                               [&]<class V>(int32_t i, V samples) __attribute__((always_inline)) {
			                               phase_of(samples * depth.template next<V>()).StoreTo(offsets + i);
		                               });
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

	/// A phase offset of @p cycles, UQ32: whole cycles wrap away. |cycles| below 64 (kMaxCycles times the
	/// sine's peak): converted with 25 fractional bits so it can't saturate, then shifted up to 32, the whole cycles
	/// falling off the top. 2^-25 of a cycle is finer than a float near 64 holds anyway
	template <class V>
	[[gnu::always_inline]] static UintOf<V> phase_of(V cycles) {
		static_assert(kMaxCycles * Core::kPeak < 64.f, "phase_of converts with 25 fractional bits: ±64 cycles at most");
		return cycles.template ConvertTo<int32_t, 25>().template As<uint32_t>().template ShiftLeft<7>();
	}
};

} // namespace deluge::dsp::fixed::analog
