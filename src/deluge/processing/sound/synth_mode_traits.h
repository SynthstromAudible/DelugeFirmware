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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
		return true;
	}
	return false; // not a SynthMode: answer as the compare this replaced did
}

/// The sound has a routing between its modulators ("Mod2 dest"): in the FM mode modulator 2 can be sent to modulator 1
/// rather than the carriers, in the physical mode the exciters feed the resonators in pairs, in a chain or all into
/// both. Otherwise each modulator stays on its own source.
constexpr bool allowsModulatorRouting(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::RINGMOD:
	case SynthMode::VIRTUAL_ANALOG:
		return false;
	case SynthMode::FM:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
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
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
		return true;
	case SynthMode::FM:
		return false;
	}
	return true; // not a SynthMode: answer as the compare this replaced did
}

/// The sources are the virtual analog engine's oscillators, whose state is the analog member of each unison part's
/// OscAuxData: so code for other osc types (the supersaw's side phases) must leave that union alone.
constexpr bool usesAnalogOscillators(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::FM:
	case SynthMode::RINGMOD:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
		return false;
	case SynthMode::VIRTUAL_ANALOG:
		return true;
	}
	return false;
}

/// Each source is a pair: a unit of the engine's own (an oscillator, an exciter) and a warper on it (a warp, a
/// resonator), and the FM mode's params are their timbre, colour and shape (the virtual analog engine's mapping,
/// voice_virtual_analog.cpp). So a modulator has a warp type and a ratio, saved with it; the oscillator and modulator
/// menus take the pair's names; and the engine ramps those params itself.
constexpr bool hasPairedSources(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::FM:
	case SynthMode::RINGMOD:
		return false;
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
		return true;
	}
	return false;
}

/// The sources are the physical engine's exciters and resonators (src/dsp/fixed/osc/physical), whose state a voice
/// keeps apart from its unison parts (Voice::physical_)
constexpr bool usesPhysicalModels(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::FM:
	case SynthMode::RINGMOD:
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::KEOS:
		return false;
	case SynthMode::PHYSICAL:
		return true;
	}
	return false;
}

/// The sources are the Keos engine's wavetable oscillators (src/dsp/keos), whose state a voice keeps apart from its
/// unison parts (Voice::keos_): two wavetable oscillators with an FM pair, a sub, noise, per-osc character, an SVF
/// filter and the AIR exciter.
constexpr bool usesKeosModels(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::FM:
	case SynthMode::RINGMOD:
	case SynthMode::VIRTUAL_ANALOG:
	case SynthMode::PHYSICAL:
		return false;
	case SynthMode::KEOS:
		return true;
	}
	return false;
}

/// The Deluge's unison parts are available. PHYSICAL and KEOS pin unison to 1 (Sound::setSynthMode()): their
/// engines own the voice's state and render one note each — Keos's pseudo-unison is the engine's own light
/// unison, physical's exciters are per-voice — so their unison menus are hidden and setNumUnison clamps to 1.
/// (A KEOS voice with numUnison > 1 and a spread would render a mono stream into the stereo unison buffer.)
constexpr bool allowsUnison(SynthMode mode) {
	switch (mode) {
	case SynthMode::SUBTRACTIVE:
	case SynthMode::FM:
	case SynthMode::RINGMOD:
	case SynthMode::VIRTUAL_ANALOG:
		return true;
	case SynthMode::PHYSICAL:
	case SynthMode::KEOS:
		return false;
	}
	return true; // not a SynthMode: answer as the permissive default
}

// Pin every answer, so a change to one is deliberate.
namespace pinned {
constexpr SynthMode S = SynthMode::SUBTRACTIVE;
constexpr SynthMode F = SynthMode::FM;
constexpr SynthMode R = SynthMode::RINGMOD;
constexpr SynthMode V = SynthMode::VIRTUAL_ANALOG;
constexpr SynthMode P = SynthMode::PHYSICAL;
constexpr SynthMode K = SynthMode::KEOS;
// The physical mode answers every predicate the virtual analog mode's way but its engine's own, and its routing
constexpr bool samePairs =
    hasModulators(P) == hasModulators(V) && hasCarrierFeedback(P) == hasCarrierFeedback(V)
    && oscTypeApplies(P) == oscTypeApplies(V) && mayHaveResourceOscillators(P) == mayHaveResourceOscillators(V)
    && allowsSampleOscillators(P) == allowsSampleOscillators(V)
    && limitsToRingmoddableOscTypes(P) == limitsToRingmoddableOscTypes(V)
    && sourceVolumeApplies(P) == sourceVolumeApplies(V) && requiresBothSources(P) == requiresBothSources(V)
    && hasNoise(P) == hasNoise(V) && allowsOscSync(P) == allowsOscSync(V)
    && appliesOverallAmplitudeAfterFilter(P) == appliesOverallAmplitudeAfterFilter(V)
    && allowsFilterCycling(P) == allowsFilterCycling(V);
static_assert(samePairs);
// The Keos mode answers every predicate the physical mode's way but its engine's own
constexpr bool keosSameAsPhysical =
    hasModulators(K) == hasModulators(P) && hasCarrierFeedback(K) == hasCarrierFeedback(P)
    && oscTypeApplies(K) == oscTypeApplies(P) && mayHaveResourceOscillators(K) == mayHaveResourceOscillators(P)
    && allowsSampleOscillators(K) == allowsSampleOscillators(P)
    && limitsToRingmoddableOscTypes(K) == limitsToRingmoddableOscTypes(P)
    && sourceVolumeApplies(K) == sourceVolumeApplies(P) && requiresBothSources(K) == requiresBothSources(P)
    && hasNoise(K) == hasNoise(P) && allowsOscSync(K) == allowsOscSync(P)
    && appliesOverallAmplitudeAfterFilter(K) == appliesOverallAmplitudeAfterFilter(P)
    && allowsFilterCycling(K) == allowsFilterCycling(P) && hasPairedSources(K) == hasPairedSources(P)
    && allowsUnison(K) == allowsUnison(P) && !usesAnalogOscillators(K) && !usesPhysicalModels(K) && usesKeosModels(K);
static_assert(keosSameAsPhysical);
static_assert(!hasModulators(S) && hasModulators(F) && !hasModulators(R) && hasModulators(V));
static_assert(!allowsModulatorRouting(S) && allowsModulatorRouting(F) && !allowsModulatorRouting(R)
              && !allowsModulatorRouting(V) && allowsModulatorRouting(P));
static_assert(!hasCarrierFeedback(S) && hasCarrierFeedback(F) && !hasCarrierFeedback(R) && hasCarrierFeedback(V));
static_assert(oscTypeApplies(S) && !oscTypeApplies(F) && oscTypeApplies(R) && oscTypeApplies(V));
static_assert(mayHaveResourceOscillators(S) && !mayHaveResourceOscillators(F) && mayHaveResourceOscillators(R)
              && !mayHaveResourceOscillators(V));
static_assert(allowsSampleOscillators(S) && !allowsSampleOscillators(F) && !allowsSampleOscillators(R)
              && !allowsSampleOscillators(V));
static_assert(!limitsToRingmoddableOscTypes(S) && !limitsToRingmoddableOscTypes(F) && limitsToRingmoddableOscTypes(R)
              && limitsToRingmoddableOscTypes(V));
static_assert(sourceVolumeApplies(S) && sourceVolumeApplies(F) && !sourceVolumeApplies(R) && sourceVolumeApplies(V));
static_assert(!requiresBothSources(S) && !requiresBothSources(F) && requiresBothSources(R) && !requiresBothSources(V));
static_assert(hasNoise(S) && !hasNoise(F) && hasNoise(R) && hasNoise(V));
static_assert(allowsOscSync(S) && !allowsOscSync(F) && allowsOscSync(R) && !allowsOscSync(V));
static_assert(appliesOverallAmplitudeAfterFilter(S) && !appliesOverallAmplitudeAfterFilter(F)
              && appliesOverallAmplitudeAfterFilter(R) && appliesOverallAmplitudeAfterFilter(V));
static_assert(allowsFilterCycling(S) && !allowsFilterCycling(F) && allowsFilterCycling(R) && allowsFilterCycling(V));
static_assert(!usesAnalogOscillators(S) && !usesAnalogOscillators(F) && !usesAnalogOscillators(R)
              && usesAnalogOscillators(V) && !usesAnalogOscillators(P));
static_assert(!hasPairedSources(S) && !hasPairedSources(F) && !hasPairedSources(R) && hasPairedSources(V)
              && hasPairedSources(P));
static_assert(!usesPhysicalModels(S) && !usesPhysicalModels(F) && !usesPhysicalModels(R) && !usesPhysicalModels(V)
              && usesPhysicalModels(P));
static_assert(!usesKeosModels(S) && !usesKeosModels(F) && !usesKeosModels(R) && !usesKeosModels(V) && !usesKeosModels(P)
              && usesKeosModels(K));
} // namespace pinned

} // namespace synth_mode
