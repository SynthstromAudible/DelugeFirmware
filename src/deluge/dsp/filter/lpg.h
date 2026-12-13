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
#include "dsp/filter/lpg_kernel.h"
#include "util/fast_divide.h"
#include "util/fixedpoint.h"

namespace deluge::dsp::filter {

/// The vactrol lowpass gate (FilterMode::LPG, LPF slot only, voices only): a cell lit by the voice's level that drives
/// both its VCA and a 2-pole lowpass. The arithmetic and the control law are in lpg_kernel.h.
///
/// - Frequency: the brightness with the cell fully lit; a louder note is brighter still, a quieter or decaying one
///   darker. In this mode the knob covers ~23 Hz to 16 kHz (lpg::compressFrequency()).
/// - Resonance ("Speed"): the cell's speed, from fast (0) to slow (the top), and with it how steeply the cutoff
///   follows the cell. There is no resonance.
/// - Morph ("Combo"): how much of the level the cell sets, from none (0, a filter only) to all (a full gate).
///
/// Unlike the other filters it never runs as a pass of FilterSet's: a voice's output loop runs it (Voice::render),
/// stepping the cell once a render (control()), then taking the block's coefficient ramp (begin()) and handing the
/// poles back (end()). There's no voice to light it in the filters of kits, audio clips and the song, so it isn't
/// offered there. A gate switched on mid-note starts dark, so it may click: it's left to.
///
/// When it sets the level, the voice rings out after envelope 1 ends, until the cell has gone dark (keepRinging()),
/// unless the voice is being cut short (cutTail()).
class LpgFilter : public Filter<LpgFilter> {
public:
	LpgFilter() = default;

	q31_t setConfig(q31_t frequency, q31_t resonance, FilterMode lpfMode, q31_t morph, q31_t filterGain) {
		// The filter set configures its filters whenever any of their knobs moves - every render, with a cable to the
		// LPF frequency - so each mapping is only worked out again when its knob moves
		if (!configured_ || resonance != resonance_) {
			speed_ = lpg::Speed::fromKnob(lshiftAndSaturate<2>(resonance)); // raw resonance is 0..2^29
			resonance_ = resonance;
		}
		if (!configured_ || morph != morph_) {
			mode_ = lpg::Mode::fromKnob(morph); // morph arrives in q31 (Filter::configure)
			morph_ = morph;
		}
		if (!configured_ || frequency != frequency_) {
			knobFrequency_ = lpg::compressFrequency(frequency);
			frequency_ = frequency;
		}
		configured_ = true;
		retarget_ = true;
		// The stages' gain is 1 at DC, the SVF's 1.5: made up here, in the gain the sources are rendered at, rather
		// than with a multiply a sample, so switching a sound between the two keeps its level
		return add_saturate(filterGain, filterGain >> 1);
	}

	/// A render's control, after setConfig(): steps the cell towards `light` (the voice's overallOscAmplitude) and
	/// aims this block's coefficient ramp at the result. Returns the level for the end of the block, in
	/// overallOscAmplitude's units: the cell's, the light's or a blend, as the mode says - or the light itself if
	/// `levelFromGate` is false (FM, whose level goes into its carriers before the filter: there the gate is a filter
	/// only).
	q31_t control(q31_t light, int32_t numSamples, bool levelFromGate) {
		float cell = lpg::stepCell(cell_, lpg::lightFor(light), speed_, numSamples);
		// A held note's cell settles on its light and stays there: then, with the knobs where they were, so does the
		// coefficient
		if (cell != cell_ || retarget_) {
			cell_ = cell;
			target_ = lpg::coefficientForCell(cell_, knobFrequency_, speed_.steepness);
			retarget_ = false;
		}
		return levelFromGate ? lpg::levelForCell(cell_, light, mode_) : light;
	}

	/// Whether the level control() returns is (partly) the cell's, rather than the light's alone (filter only)
	[[nodiscard]] bool drivesLevel() const { return mode_.drivesLevel; }

	/// For a voice whose envelope 1 has ended: whether it should keep going for the gate's tail. The gate sets its
	/// level (as control() returned it), that level is still above the floor, and the voice isn't being cut short
	bool keepRinging(q31_t level) {
		ringing_ = mode_.drivesLevel && !tailCut_ && level > lpg::kTailFloor;
		return ringing_;
	}
	/// The voice is past envelope 1 and still sounding for the gate's tail. Voice limits and culling must count it as
	/// a live voice (the lowest priority one: its envelope is off), not as one already fading out
	[[nodiscard]] bool ringingOut() const { return ringing_ && !tailCut_; }
	/// The voice is being released fast or cut off (stolen, culled, mono): it ends with envelope 1, no tail
	void cutTail() { tailCut_ = true; }
	/// A new note: it may ring out again
	void allowTail() {
		tailCut_ = false;
		ringing_ = false;
	}

	/// This block's gate for the voice's output loop: the coefficient's ramp from the last block's to this one's and
	/// the poles, to be handed back to end() after the loop
	lpg::Running begin(int32_t numSamples) {
		q31_t increment = (target_ == coefficient_) ? 0 : divideBySmall(target_ - coefficient_, numSamples);
		lpg::Running running{l_, r_, coefficient_, increment};
		coefficient_ = target_;
		return running;
	}
	void end(const lpg::Running& running) {
		l_ = running.left;
		r_ = running.right;
	}

	/// All zeroes (as FilterSet::reset leaves it, for a new voice): the cell dark, the stages silent
	void resetFilter() {
		l_ = {0, 0};
		r_ = {0, 0};
		coefficient_ = 0;
		target_ = 0;
		cell_ = 0.f;
		configured_ = false;
		tailCut_ = false;
		ringing_ = false;
	}

private:
	lpg::Poles l_;
	lpg::Poles r_;
	q31_t coefficient_; // where the ramp stands (the last block's target)
	q31_t target_;      // where this block's ramp ends
	float cell_;        // the cell, relative to fully lit
	float knobFrequency_;
	lpg::Speed speed_;
	lpg::Mode mode_;
	q31_t frequency_; // the knobs knobFrequency_, speed_ and mode_ were worked out from
	q31_t resonance_;
	q31_t morph_;
	bool configured_; // they're valid (all zeroes, as a new voice's filter set is, isn't)
	bool retarget_;   // the knobs have moved since target_ was worked out
	bool tailCut_;    // the voice is being cut short: no ring-out (cutTail())
	bool ringing_;    // the voice is being kept going for the gate's tail (keepRinging())
};

} // namespace deluge::dsp::filter
