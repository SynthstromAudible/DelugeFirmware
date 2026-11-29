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

#include "definitions_cxx.hpp"

/// What each SynthMode does, as one table of predicates.
///
/// Code that behaves differently per mode asks one of these instead of comparing the mode. Each predicate is a switch
/// with no default, so adding a SynthMode fails the build (-Werror=switch) at every predicate until the new mode's
/// answer is written down. A value that isn't a SynthMode gets the answer the plain `==`/`!=` compare it replaced
/// gave, so each predicate compiles to exactly that compare.
///
/// The static_asserts at the bottom pin each predicate's answer for every mode.
namespace synth_mode {

/// The sound has FM modulator oscillators: their params, menus, phases and file tags.
constexpr bool hasModulators(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::RINGMOD:
		return false;
	case SynthMode::FM:
		return true;
	}
	return false; // not a SynthMode: answer as the compare this replaced did
}

/// The sources' carrier feedback params are patchable, editable and rendered.
constexpr bool hasCarrierFeedback(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::RINGMOD:
		return false;
	case SynthMode::FM:
		return true;
	}
	return false; // not a SynthMode: answer as the compare this replaced did
}

/// The sources' osc type is in effect: it can be chosen, is saved, and its pulse width and wave index are used.
/// Otherwise every source renders as a sine whatever its stored osc type.
constexpr bool oscTypeApplies(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::RINGMOD:
		return true;
	case SynthMode::FM:
		return false;
	}
	return true; // not a SynthMode: answer as the compare this replaced did
}

/// A source's osc type may be one backed by a resource: a sample, a wavetable, an audio input or a DX7 voice.
/// Otherwise code can skip checking for them.
constexpr bool mayHaveResourceOscillators(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::RINGMOD:
		return true;
	case SynthMode::FM:
		return false;
	}
	return true; // not a SynthMode: answer as the compare this replaced did
}

/// Samples and audio inputs can be chosen as oscillators: the sample browser, the audio recorder and the sample
/// menus are available.
constexpr bool allowsSampleOscillators(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
		return true;
	case SynthMode::FM:
	case SynthMode::RINGMOD:
		return false;
	}
	return false; // not a SynthMode: answer as the compare this replaced did
}

/// Osc types are limited to kLastRingmoddableOscType, so the only file a source can load is a wavetable.
constexpr bool limitsToRingmoddableOscTypes(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::FM:
		return false;
	case SynthMode::RINGMOD:
		return true;
	}
	return false; // not a SynthMode: answer as the compare this replaced did
}

/// Each source's volume param sets its level, and a source at zero volume is inactive.
/// Otherwise both sources are always active and are multiplied together at a fixed level.
constexpr bool sourceVolumeApplies(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::FM:
		return true;
	case SynthMode::RINGMOD:
		return false;
	}
	return true; // not a SynthMode: answer as the compare this replaced did
}

/// A note can only sound if both sources can: one that can't (say, a wavetable with no file) silences the voice.
constexpr bool requiresBothSources(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::FM:
		return false;
	case SynthMode::RINGMOD:
		return true;
	}
	return false; // not a SynthMode: answer as the compare this replaced did
}

/// The noise source is rendered, and its volume param is patchable and has a menu.
constexpr bool hasNoise(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::RINGMOD:
		return true;
	case SynthMode::FM:
		return false;
	}
	return true; // not a SynthMode: answer as the compare this replaced did
}

/// Oscillator sync (osc A resetting osc B) is available.
constexpr bool allowsOscSync(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::RINGMOD:
		return true;
	case SynthMode::FM:
		return false;
	}
	return true; // not a SynthMode: answer as the compare this replaced did
}

/// The overall (VCA) amplitude is applied after the filter. Otherwise it's folded into each carrier's amplitude,
/// along with the unison compensation, to save a multiply per sample.
constexpr bool appliesOverallAmplitudeAfterFilter(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::RINGMOD:
		return true;
	case SynthMode::FM:
		return false;
	}
	return true; // not a SynthMode: answer as the compare this replaced did
}

/// A mod knob set to a filter frequency can be switched between LPF, HPF and EQ by pressing it.
constexpr bool allowsFilterCycling(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::RINGMOD:
		return true;
	case SynthMode::FM:
		return false;
	}
	return true; // not a SynthMode: answer as the compare this replaced did
}

// Pin every answer, so a change to one is deliberate.
namespace pinned {
constexpr SynthMode S = SynthMode::SUBTRACTIVE;
constexpr SynthMode F = SynthMode::FM;
constexpr SynthMode R = SynthMode::RINGMOD;
static_assert(!hasModulators(S) && hasModulators(F) && !hasModulators(R));
static_assert(!hasCarrierFeedback(S) && hasCarrierFeedback(F) && !hasCarrierFeedback(R));
static_assert(oscTypeApplies(S) && !oscTypeApplies(F) && oscTypeApplies(R));
static_assert(mayHaveResourceOscillators(S) && !mayHaveResourceOscillators(F) && mayHaveResourceOscillators(R));
static_assert(allowsSampleOscillators(S) && !allowsSampleOscillators(F) && !allowsSampleOscillators(R));
static_assert(!limitsToRingmoddableOscTypes(S) && !limitsToRingmoddableOscTypes(F) && limitsToRingmoddableOscTypes(R));
static_assert(sourceVolumeApplies(S) && sourceVolumeApplies(F) && !sourceVolumeApplies(R));
static_assert(!requiresBothSources(S) && !requiresBothSources(F) && requiresBothSources(R));
static_assert(hasNoise(S) && !hasNoise(F) && hasNoise(R));
static_assert(allowsOscSync(S) && !allowsOscSync(F) && allowsOscSync(R));
static_assert(appliesOverallAmplitudeAfterFilter(S) && !appliesOverallAmplitudeAfterFilter(F)
              && appliesOverallAmplitudeAfterFilter(R));
static_assert(allowsFilterCycling(S) && !allowsFilterCycling(F) && allowsFilterCycling(R));
} // namespace pinned

} // namespace synth_mode
