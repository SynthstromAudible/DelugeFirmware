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
#include <algorithm>
#include <array>
#include <cstdint>

namespace deluge::dsp::filter {

/// The SID's filter, from reSID 0.16's model (FilterMode::SID_6581 and SID_8580, LPF slot): a 2-pole state variable
/// filter whose lowpass, bandpass and highpass outputs can be mixed, as the chip's mode bits mix them.
///
/// - Frequency is the chip's 11-bit cutoff register, FC: the knob's 0 to 50 runs FC 0 to 2047 evenly, as the chip's
///   register runs, and each chip's curve turns FC into the cutoff. The 6581's is reSIDfp's, measured from it: about
///   290 Hz to FC 352, never closing, then rising to 23 kHz in a sawtooth, falling back at every 128th step, the most
///   half way (11.3 kHz to 10.1 kHz) and at 512 (2.5 to 1.9 kHz). The 8580's is reSID 0.16's points joined by its
///   spline, nearly straight, 0 to 12.5 kHz
/// - Resonance is the chip's, smoothly rather than in its 16 steps. The 6581's is mild: Q from 0.707 to 1.707
///   (reSID 0.16's 0.707 + res / 15). The 8580's is stronger: Q from 0.707 to 2.59 (reSID 1.0's 1 / Q = 2^((4 − res)
///   / 8), from measurements of the chip, which 0.16 didn't have)
/// - Morph sweeps the mode bits' mixes, crossfading between neighbours: LP, LP+BP, BP, BP+HP, HP, HP+LP (a notch), all
///   three. The chip's bandpass comes out inverted against its lowpass and highpass, so the mixes keep that sign: LP+BP
///   is not a plain sum
/// - The 6581 distorts, as the real chip's filter does and reSID 0.16's doesn't, fitted to reSIDfp's circuit model
///   (libresidfp: its filter's lowpass output, sines in at levels from half a voice to two, cutoffs from 267 Hz to
///   20 kHz, within about 4 dB). On the chip each integrator's resistor is a transistor, whose current bends with the
///   voltage across it, more on one side than the other; here each integrator's input goes through x − x² / 2V,
///   limited softly. That voltage is larger the lower the cutoff, below the signal's frequencies, so the 6581 is
///   nearly clean wide open and gritty closed down, mostly in its 2nd harmonic: one full-level voice (a wave peaking
///   at about 1.6% of full scale, as the SID engine's voices reach the filter) at 220 Hz comes out with its 2nd
///   harmonic at about −46 dB with the filter open, −34 dB at a 3.5 kHz cutoff, −18 dB at 900 Hz. Louder, more;
///   turning the oscillators down cleans it up. The bend leaves a DC offset, up to about −20 dB against the note,
///   which a high-pass at 3 Hz takes out (the C64's output has one too, at 1.6 Hz): the voice's envelope comes after
///   the filter, and would make a thump of it. The 8580, much cleaner on the real chip, stays linear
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
	/// @p chip's Q at resonance @p amount (0 to 1: the chip's res 0 to 15)
	static float resonanceQ(Chip chip, float amount);

	/// The 6581's integrator resistor at a cutoff: what bends an integrator's input (gainedResistor())
	struct Resistor {
		float gHalfInverseV; ///< g / 2V, g the integrators' gain at that cutoff
		float inverseLimit;  ///< 1 / (kSoft · V)
	};
	/// The resistor for a cutoff of @p hz, where the integrators' gain is @p g: V = kV · (hz / 1 kHz)^−¼
	static Resistor resistorAt(float hz, float g);
	/// An integrator's input @p x through the 6581's resistor, times the integrators' gain @p g: limited softly to
	/// kSoft · V (u = x / (1 + |x| / kSoft V)), then u − u² / 2V. Slope 1 at 0; it compresses one side and stretches
	/// the other, staying bounded and rising. Worked out as u · (g − (g / 2V) · u): on the A9 each step waits for the
	/// one before, so the fewer in a row, the quicker
	[[gnu::always_inline]] static float gainedResistor(float x, float g, const Resistor& r) {
		const float u = x / (1.f + (std::abs(x) * r.inverseLimit));
		return u * (g - (r.gHalfInverseV * u));
	}
	/// The 6581's input stage on an input @p x before kDrive: a little bend, d + kEven · d² for d = kDrive · x, worked
	/// out as x · (kDrive + kEven · kDrive² · x)
	static float inputStage(float x) { return x * (kDrive + (kEven * kDrive * kDrive * x)); }

	/// What the 6581 multiplies its input by first, and divides its output by after: a full-level SID oscillator
	/// (peaks at about 0.016 of full scale, going in) reaches 0.5, a full voice's level on the chip in reSIDfp's terms
	static constexpr float kDrive = 31.f;
	// Fitted to reSIDfp (see the class's comment)
	static constexpr float kV = 0.173f;   ///< V at a 1 kHz cutoff, in kDrive's units
	static constexpr float kSoft = 0.75f; ///< Where the soft limit levels off, in V
	static constexpr float kEven = 0.02f; ///< The input stage's bend: its 2nd harmonic
	/// The 6581's DC blocker: a one-pole high-pass at 3 Hz, y = x − x₋₁ + kDcPole · y₋₁
	static constexpr float kDcPole = 1.f - (2.f * 3.14159265f * 3.f / 44100.f);

private:
	struct State {
		float s1; ///< The integrators' states
		float s2;
		float dcIn; ///< The 6581's DC blocker's last input and output
		float dcOut;
	};
	struct Coeffs {
		float g;            ///< tan(π · cutoff / sample rate)
		float scale;        ///< 1 / (1 + g / Q + g²)
		float dampingScale; ///< (1 / Q + g) · scale, for the highpass's feedback
		float low;          ///< Each output's level in the output, signs and gain included
		float band;
		float high;
		Resistor resistor; ///< The 6581's, at this cutoff
	};
	template <bool kDistorts>
	[[gnu::always_inline]] static float step(float input, State& state, const Coeffs& c);
	template <bool kDistorts>
	void filterMonoAs(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement);
	template <bool kDistorts>
	void filterStereoAs(q31_t* startSample, q31_t* endSample);

	Coeffs c_{};
	bool distorts_ = false; ///< The 6581
	State l{};
	State r{};
};

} // namespace deluge::dsp::filter
