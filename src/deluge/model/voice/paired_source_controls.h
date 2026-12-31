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
#include "processing/sound/synth_mode_traits.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

class Sound;

/// What a warper does (the Mod 1 and Mod 2 menus' type). The virtual analog mode offers OFF to
/// PHASE_DISTORTION, the physical mode OFF and its resonators (kPhysicalWarpTypes); each takes the other's as OFF.
/// Saved as warpTypeToString()
enum class AnalogWarpType : uint8_t {
	OFF,
	FM,   ///< Phase modulates its target, while its level is up
	SYNC, ///< Restarts its target's phase every cycle
	RING, ///< Multiplies its target's output, while its level is up
	/// Reads its target at a smooth function of its phase, while its level is up
	PHASE_DISTORTION,
	STRING, ///< Physical: a string its exciter plucks or strikes or bows
	BAR,    ///< Physical: a bar's modes, free to a marimba's
	BELL,   ///< Physical: a bell's modes, a minor-third church bell's to a major-third one's
	DRUM,   ///< Physical: a drum's modes, a membrane's to a timpani's
};
/// The virtual analog mode's warp types, in its menu's order: the enum's first five
inline constexpr int32_t kNumAnalogWarpTypes = 5;
/// The physical mode's, in its menu's order
inline constexpr std::array kPhysicalWarpTypes{AnalogWarpType::OFF, AnalogWarpType::STRING, AnalogWarpType::BAR,
                                               AnalogWarpType::BELL, AnalogWarpType::DRUM};

/// A modulator's controls, as a warper's: what its menus, its shortcut pads and its cables are for
enum class WarperControl : uint8_t {
	RATIO,    ///< Its transpose (its ratio, in the virtual analog and physical modes)
	LEVEL,    ///< Its level: a warper's colour
	FEEDBACK, ///< Its feedback: a warper's shape
	TIMBRE,   ///< Its pulse width: a warper's own timbre, a resonator's damping
	PHASE,    ///< Its retrigger phase: where a warper's own wave starts
};

/// Whether a warper of type @p type reads @p control, as the engines have it: FM and ring read a sine's ratio, depth
/// and feedback (warps/fm.h, warps/ring.h), and sync only its master's ratio (warps/sync.h). Each has a wave of its own
/// that starts where its retrigger phase says. Phase distortion reads them all: its bends' number, amount, sharpness,
/// symmetry and place in the cycle (warps/phase_distortion.h). A resonator reads its ratio, its level, its stiffness or
/// structure and its damping (physical/part.h). A resonator has no wave of its own, so it has no retrigger phase. A new
/// warp type fails the build here (-Werror=switch) until its row is filled in
constexpr bool warpUses(AnalogWarpType type, WarperControl control) {
	using enum WarperControl;
	switch (type) {
	case AnalogWarpType::OFF:
		return false;
	case AnalogWarpType::FM:
	case AnalogWarpType::RING:
		return control != TIMBRE;
	case AnalogWarpType::SYNC:
		return control == RATIO || control == PHASE;
	case AnalogWarpType::PHASE_DISTORTION:
		return true;
	case AnalogWarpType::STRING:
	case AnalogWarpType::BAR:
	case AnalogWarpType::BELL:
	case AnalogWarpType::DRUM:
		return control != PHASE;
	}
	return false;
}

/// Whether modulator control @p control applies to a sound of mode @p mode whose modulator is of type @p type: what its
/// menu item and shortcut pad show for, and what a cable may go to. In the FM mode every control but the timbre,
/// whatever the type. In the virtual analog and physical modes what the type reads. The other mode's types count as
/// OFF, as the type menu shows them
constexpr bool modulatorControlApplies(SynthMode mode, AnalogWarpType type, WarperControl control) {
	if (!synth_mode::hasModulators(mode)) {
		return false;
	}
	if (!synth_mode::hasPairedSources(mode)) {
		return control != WarperControl::TIMBRE;
	}
	const bool ownType = synth_mode::usesPhysicalModels(mode)
	                         ? std::ranges::find(kPhysicalWarpTypes, type) != kPhysicalWarpTypes.end()
	                         : static_cast<int32_t>(type) < kNumAnalogWarpTypes;
	return ownType && warpUses(type, control);
}

constexpr char const* warpTypeToString(AnalogWarpType type) {
	switch (type) {
	case AnalogWarpType::OFF:
		return "off";
	case AnalogWarpType::FM:
		return "fm";
	case AnalogWarpType::SYNC:
		return "sync";
	case AnalogWarpType::RING:
		return "ring";
	case AnalogWarpType::PHASE_DISTORTION:
		return "phaseDistortion";
	case AnalogWarpType::STRING:
		return "string";
	case AnalogWarpType::BAR:
		return "bar";
	case AnalogWarpType::BELL:
		return "bell";
	case AnalogWarpType::DRUM:
		return "drum";
	}
	return "fm";
}

inline AnalogWarpType stringToWarpType(char const* string) {
	if (!strcmp(string, "off")) {
		return AnalogWarpType::OFF;
	}
	if (!strcmp(string, "sync")) {
		return AnalogWarpType::SYNC;
	}
	if (!strcmp(string, "ring")) {
		return AnalogWarpType::RING;
	}
	if (!strcmp(string, "phaseDistortion")) {
		return AnalogWarpType::PHASE_DISTORTION;
	}
	if (!strcmp(string, "string")) {
		return AnalogWarpType::STRING;
	}
	if (!strcmp(string, "bar")) {
		return AnalogWarpType::BAR;
	}
	if (!strcmp(string, "bell")) {
		return AnalogWarpType::BELL;
	}
	if (!strcmp(string, "drum")) {
		return AnalogWarpType::DRUM;
	}
	return AnalogWarpType::FM;
}

/// Which of a physical sound's exciters feed which of its resonators (the Mod 2 destination menu in the physical mode).
/// Its values are physical::Routing's (voice_physical.cpp checks). Saved as physicalRoutingToString()
enum class PhysicalRouting : uint8_t {
	PAIRS,    ///< Each exciter into its own resonator
	CHAIN,    ///< Both exciters into resonator 1, which sounds through resonator 2
	PARALLEL, ///< Both exciters into both resonators
};

constexpr char const* physicalRoutingToString(PhysicalRouting routing) {
	switch (routing) {
	case PhysicalRouting::PAIRS:
		return "pairs";
	case PhysicalRouting::CHAIN:
		return "chain";
	case PhysicalRouting::PARALLEL:
		return "parallel";
	}
	return "pairs";
}

/// The routing @p string names, and Pairs for anything else
inline PhysicalRouting stringToPhysicalRouting(char const* string) {
	if (!strcmp(string, "chain")) {
		return PhysicalRouting::CHAIN;
	}
	if (!strcmp(string, "parallel")) {
		return PhysicalRouting::PARALLEL;
	}
	return PhysicalRouting::PAIRS;
}

/// The most a modulator's ratio goes to, in hundredths
inline constexpr int32_t kMaxWarpRatio = 3200;

/// What turning a modulator's ratio changes it by, in hundredths
inline constexpr int32_t kWarpRatioStep = 50;

/// The subharmonics 1/2 to 1/12 as ratios in hundredths, each to the nearest: these stand for them exactly
/// (warpRatio()). 1/13 would be 1/12's 8
inline constexpr std::array<uint8_t, 11> kSubharmonicRatios{50, 33, 25, 20, 17, 14, 13, 11, 10, 9, 8};

/// Which subharmonic a ratio of @p hundredths is: n for 1/n, or 0 for none
constexpr int32_t subharmonicOf(int32_t hundredths) {
	const auto found = std::ranges::find(kSubharmonicRatios, hundredths);
	return found == kSubharmonicRatios.end() ? 0 : static_cast<int32_t>(found - kSubharmonicRatios.begin()) + 2;
}

/// The ratio @p hundredths plays at
constexpr float warpRatio(int32_t hundredths) {
	const int32_t subharmonic = subharmonicOf(hundredths);
	return subharmonic != 0 ? 1.f / static_cast<float>(subharmonic) : static_cast<float>(hundredths) * 0.01f;
}

/// A ratio of @p hundredths turned by @p steps: by halves down to 1/2, then by subharmonics to 1/12. From between two
/// it lands on the next that way
constexpr int32_t steppedWarpRatio(int32_t hundredths, int32_t steps) {
	for (; steps > 0; steps--) {
		if (hundredths >= kWarpRatioStep) {
			hundredths += kWarpRatioStep - (hundredths % kWarpRatioStep);
			continue;
		}
		// The smallest above it, from the end: the first is above everything here
		auto next = kSubharmonicRatios.end() - 1;
		while (*next <= hundredths) {
			next--;
		}
		hundredths = *next;
	}
	for (; steps < 0; steps++) {
		if (hundredths > kWarpRatioStep) {
			hundredths = (hundredths - 1) / kWarpRatioStep * kWarpRatioStep;
			continue;
		}
		const auto next = std::ranges::find_if(kSubharmonicRatios, [&](int32_t ratio) { return ratio < hundredths; });
		if (next != kSubharmonicRatios.end()) {
			hundredths = *next;
		}
	}
	return std::min(hundredths, kMaxWarpRatio);
}

/// A modulator's pitch as a ratio of its target's, in hundredths: @p stored (Sound::analogWarpRatios) once it's set,
/// before that its transpose (@p transpose semitones and @p cents) as a ratio, to the nearest hundredth
inline int32_t warpRatioHundredths(int32_t stored, int32_t transpose, int32_t cents) {
	if (stored > 0) {
		return stored;
	}
	const float semitones = static_cast<float>(transpose) + (static_cast<float>(cents) * 0.01f);
	const auto ratio = static_cast<int32_t>(std::lround(100.f * std::exp2(semitones * (1.f / 12.f))));
	return std::clamp<int32_t>(ratio, 1, kMaxWarpRatio);
}

/// Where a phase distortion warper's bends start for them to be in step with an oscillator at @p oscillatorPhase, as if
/// both had started together: that times their ratio, and @p position, the modulator's retrigger phase, on from there.
/// At a whole number of bends a cycle they're then in the same place whatever phase the oscillator was at. The phases
/// are UQ32. The ratio is as they're rendered at: @p ratioHundredths times @p pitchAdjust, the modulator's patched
/// pitch (a factor, 2^24 for none)
constexpr uint32_t bendsInStep(uint32_t oscillatorPhase, int32_t ratioHundredths, int32_t pitchAdjust,
                               uint32_t position) {
	constexpr uint64_t kMostBends = static_cast<uint64_t>(kMaxWarpRatio / 100) << 24;
	const auto pitch = static_cast<uint32_t>(pitchAdjust);
	const auto subharmonic = static_cast<uint32_t>(subharmonicOf(ratioHundredths));
	const uint64_t bends =
	    std::min(subharmonic != 0 ? pitch / subharmonic : static_cast<uint64_t>(ratioHundredths) * pitch / 100u,
	             kMostBends); // Q24
	return static_cast<uint32_t>((oscillatorPhase * bends) >> 24) + position;
}

/// The most a modulator is detuned from its ratio (Sound::analogWarpDetunes), in cents either way
inline constexpr int32_t kMaxWarpDetune = 50;

/// What a modulator's ratio is multiplied by to detune it by @p cents: 2^(cents / 1200), to within 0.01 cents
constexpr float warpDetuneFactor(int32_t cents) {
	const float x = static_cast<float>(cents) * (0.693147f / 1200.f);
	return 1.f + x + (0.5f * x * x);
}

/// Whether an oscillator of type @p type in a sound of mode @p mode takes its colour (its wave index param) one way
/// only, as the virtual analog sine does: 0 to 50 in its menu over the param's upper half, from 0 (the param's default:
/// the plain sine) to its top, and the plain sine for anything below 0. Every other colour is bipolar over the param's
/// whole range, so this is what the colour menu (osc::source::WaveIndex) and the gold knobs and automation
/// (PatchedParamSet::knobPosToParamValue()) ask
constexpr bool analogColourIsOneWay(SynthMode mode, OscType type) {
	return synth_mode::usesAnalogOscillators(mode) && type == OscType::SINE;
}

/// What a paired-source renderer reads from a voice's params for a block (see paired_source_setup.h). A voice keeps
/// the last block's, so each block ramps from them. Four to a row, in the order their params come in, so a row is one
/// vector from the params to here and on to the engine: a voice reads these every block, for every unit, and a float
/// at a time that was most of what the mode cost a voice beyond its oscillators. Not initialised: a voice's copy is
/// filled in whole at its first block.
struct PairedSourceControls {
	/// Osc 1's timbre, osc 2's, osc 1's colour, osc 2's: about ±1
	std::array<float, 4> oscillators;
	/// Warper 1's shape, warper 2's, osc 1's, osc 2's: 0 to 1
	std::array<float, 4> shapes;
	/// Warper 1's ratio, warper 2's, warper 1's colour (its level), warper 2's
	std::array<float, 4> warpers;
	/// Warper 1's timbre (its modulator's pulse width), warper 2's: about ±1
	std::array<float, 2> timbres;
};

/// What every voice of a paired-source sound shares for a block: worked out once before its voices render
/// (Sound::render), rather than by each voice
struct PairedSourceBlock {
	/// Each source's core, as its value: an analog::Model in the virtual analog mode, a physical::Exciter in the
	/// physical mode
	std::array<uint8_t, kNumSources> models;
	/// Each warper's type, as its value, for a voice whose modulator's level is down, [0], and up, [1]. In the virtual
	/// analog mode an analog::WarpType: FM and ring only warp while the level's up. In the physical mode both rows hold
	/// the same physical::Resonator
	std::array<std::array<uint8_t, kNumModulators>, 2> warpTypes;
	/// Virtual analog mode: band limit an oscillator whose increment is above this. Unused in the physical mode
	uint32_t bandLimitAbove;
	/// What a shape param's final value is multiplied by for PairedSourceControls::shapes, in its order. 0 for an
	/// oscillator whose core doesn't use its shape
	std::array<float, 4> shapeScales;
	/// The same for PairedSourceControls::warpers: the ratios, then the colours
	std::array<float, 4> warperScales;
};

/// A virtual analog @p sound's PairedSourceBlock for the block about to render (voice_virtual_analog.cpp)
PairedSourceBlock virtualAnalogBlock(const Sound& sound);

/// The same for a physical sound (voice_physical.cpp): its exciters for models, its resonators for warp types
PairedSourceBlock physicalBlock(const Sound& sound);

/// Whether @p sound's resonator @p s sounds whatever its own exciter does, fed by the other exciter or by resonator 1
/// (voice_physical.cpp): in a physical sound whose routing isn't Pairs, any resonator that isn't OFF. Chain with one
/// resonator OFF hears the other alone, and an OFF resonator only passes its own exciter out, so neither needs anything
/// of its source. A needed resonator's source has its pitch, its state and its string line while its exciter isn't
/// part of the note
bool physicalResonatorNeeded(const Sound& sound, int32_t s);
