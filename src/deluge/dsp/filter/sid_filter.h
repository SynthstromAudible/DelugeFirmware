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

#include "dsp/filter/filter.h"
#include "util/fixedpoint.h"
#include <array>
#include <cstdint>

namespace deluge::dsp::filter {

/// The SID's filter, as reSID 0.16 models it (FilterMode::SID_6581 and SID_8580, LPF slot): a 2-pole state variable
/// filter whose lowpass, bandpass and highpass outputs can be mixed, as the chip's mode bits mix them.
///
/// - Frequency is the chip's 11-bit cutoff register, FC: the knob's 0 to 50 runs FC 0 to 2047 evenly, as the chip's
///   register runs, and each chip's curve (reSID's measured points, joined by its spline) turns FC into the cutoff.
///   The 6581's is uneven: 220 Hz across the bottom quarter, steep through the middle, dropping from 6 kHz to 4.6 kHz
///   half way, up to 18 kHz; it never closes fully. The 8580's is nearly straight, 0 to 12.5 kHz
/// - Resonance is the chip's: Q from 0.707 to 1.707 (reSID's 0.707 + res / 15), smoothly rather than in its 16 steps
/// - Morph sweeps the mode bits' mixes, crossfading between neighbours: LP, LP+BP, BP, BP+HP, HP, HP+LP (a notch), all
///   three. The chip's bandpass comes out inverted against its lowpass and highpass, so the mixes keep that sign: LP+BP
///   is not a plain sum
///
/// reSID clocks its filter at 1 MHz; here it's a zero-delay (topology-preserving) state variable filter at the sample
/// rate, which has the same response, cutoff prewarped, and is stable at any setting. In float: its arithmetic would
/// need a wide range of headroom in fixed point, and on the A9 a float multiply-add is as quick.
class SidFilter : public Filter<SidFilter> {
public:
	/// A chip's cutoff curve
	enum class Chip : uint8_t { MOS6581, MOS8580 };

	SidFilter() = default;
	q31_t setConfig(q31_t frequency, q31_t resonance, FilterMode lpfMode, q31_t lpfMorph, q31_t filterGain);
	void doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement);
	void doFilterStereo(q31_t* startSample, q31_t* endSample);
	void resetFilter() {
		l = {};
		r = {};
	}

	/// The FC register (0 to 2047, with a fraction) for a frequency param's final value: the knob's 0 to 50 is FC 0 to
	/// 2047, the knob's 25 FC's middle. Beyond the knob's range (patching) it stops at the ends
	static float cutoffRegister(q31_t frequency);
	/// @p chip's cutoff in Hz at FC @p fc (0 to 2047), as reSID's spline through its points gives it
	static float cutoffHz(Chip chip, float fc);

	/// The mode bits' mix at morph @p morph (0 to 1): each output's level, the chip's signs left out (all 0 or more)
	struct Mix {
		float low;
		float band;
		float high;
	};
	static Mix mixAt(float morph);

private:
	struct State {
		float s1; ///< The integrators' states
		float s2;
	};
	struct Coeffs {
		float g;       ///< tan(π · cutoff / sample rate)
		float damping; ///< 1 / Q + g, for the highpass's feedback
		float scale;   ///< 1 / (1 + g / Q + g²)
		float low;     ///< Each output's level in the output, signs and gain included
		float band;
		float high;
	};
	[[gnu::always_inline]] static float step(float input, State& state, const Coeffs& c);

	Coeffs c_{};
	State l{};
	State r{};
};

} // namespace deluge::dsp::filter
