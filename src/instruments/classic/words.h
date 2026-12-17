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

#include "synth/types/lfo_type.h"       // IWYU pragma: export — the instrument's words are the synth's enums, by name
#include "synth/types/osc_type.h"       // IWYU pragma: export — the instrument's words are the synth's enums, by name
#include "synth/types/polyphony_mode.h" // IWYU pragma: export — the instrument's words are the synth's enums, by name
#include "synth/types/sample_repeat_mode.h" // IWYU pragma: export — the instrument's words are the synth's enums, by name
#include "synth/types/synth_mode.h" // IWYU pragma: export — the instrument's words are the synth's enums, by name

#include <string_view>

namespace deluge::instruments::classic {

/// The synth's words, by which the instrument saves (the names below are their file forms).
using synth::kSourceCount;
using synth::LFOType;
using synth::OscType;
using synth::PolyphonyMode;
using synth::SampleRepeatMode;
using synth::SynthMode;

/// @brief The file name of @p mode.
/// @param mode The synth mode.
/// @return The name a file writes.
[[nodiscard]] constexpr std::string_view to_string(SynthMode mode) noexcept {
	switch (mode) {
	case SynthMode::Fm:
		return "fm";
	case SynthMode::Ringmod:
		return "ringmod";
	case SynthMode::Dx7:
		return "dx7";
	case SynthMode::Subtractive:
		break;
	}
	return "subtractive";
}

/// @brief The synth mode @p text names; anything else reads as subtractive.
/// @param text A synth mode name from a file.
/// @return The named mode.
[[nodiscard]] constexpr SynthMode parse_synth_mode(std::string_view text) noexcept {
	if (text == "fm") {
		return SynthMode::Fm;
	}
	if (text == "ringmod") {
		return SynthMode::Ringmod;
	}
	if (text == "dx7") {
		return SynthMode::Dx7;
	}
	return SynthMode::Subtractive;
}

/// @brief The file name of @p type.
/// @param type The oscillator type.
/// @return The name a file writes.
[[nodiscard]] constexpr std::string_view to_string(OscType type) noexcept {
	switch (type) {
	case OscType::Square:
		return "square";
	case OscType::Saw:
		return "saw";
	case OscType::AnalogSaw2:
		return "analogSaw";
	case OscType::Supersaw:
		return "supersaw";
	case OscType::AnalogSquare:
		return "analogSquare";
	case OscType::Sine:
		return "sine";
	case OscType::Triangle:
		return "triangle";
	case OscType::Sample:
		return "sample";
	case OscType::Wavetable:
		return "wavetable";
	case OscType::InputL:
		return "inLeft";
	case OscType::InputR:
		return "inRight";
	case OscType::InputStereo:
		return "inStereo";
	case OscType::Dx7:
		return "dx7";
	}
	return "triangle";
}

/// @brief The oscillator type @p text names; anything else reads as a triangle.
/// @param text An oscillator type name from a file.
/// @return The named type.
[[nodiscard]] constexpr OscType parse_osc_type(std::string_view text) noexcept {
	for (OscType t :
	     {OscType::Square, OscType::AnalogSquare, OscType::AnalogSaw2, OscType::Saw, OscType::Supersaw, OscType::Sine,
	      OscType::Sample, OscType::Wavetable, OscType::InputL, OscType::InputR, OscType::InputStereo, OscType::Dx7}) {
		if (text == to_string(t)) {
			return t;
		}
	}
	return OscType::Triangle;
}

/// @brief The file name of @p type.
/// @param type The LFO shape.
/// @return The name a file writes.
[[nodiscard]] constexpr std::string_view to_string(LFOType type) noexcept {
	switch (type) {
	case LFOType::Square:
		return "square";
	case LFOType::Saw:
		return "saw";
	case LFOType::Sine:
		return "sine";
	case LFOType::SampleAndHold:
		return "sah";
	case LFOType::RandomWalk:
		return "rwalk";
	case LFOType::Warbler:
		return "warbler";
	case LFOType::Triangle:
		break;
	}
	return "triangle";
}

/// @brief The LFO shape @p text names; anything else reads as a triangle.
/// @param text An LFO shape name from a file.
/// @return The named shape.
[[nodiscard]] constexpr LFOType parse_lfo_type(std::string_view text) noexcept {
	for (LFOType t : {LFOType::Square, LFOType::Saw, LFOType::Sine, LFOType::SampleAndHold, LFOType::Warbler,
	                  LFOType::RandomWalk}) {
		if (text == to_string(t)) {
			return t;
		}
	}
	return LFOType::Triangle;
}

/// @brief The file name of @p mode.
/// @param mode The polyphony mode.
/// @return The name a file writes.
[[nodiscard]] constexpr std::string_view to_string(PolyphonyMode mode) noexcept {
	switch (mode) {
	case PolyphonyMode::Mono:
		return "mono";
	case PolyphonyMode::Auto:
		return "auto";
	case PolyphonyMode::Legato:
		return "legato";
	case PolyphonyMode::Choke:
		return "choke";
	case PolyphonyMode::Poly:
		break;
	}
	return "poly";
}

/// @brief The polyphony @p text names; anything else reads as poly.
/// @param text A polyphony name from a file.
/// @return The named mode.
[[nodiscard]] constexpr PolyphonyMode parse_polyphony_mode(std::string_view text) noexcept {
	if (text == "mono") {
		return PolyphonyMode::Mono;
	}
	if (text == "auto") {
		return PolyphonyMode::Auto;
	}
	if (text == "legato") {
		return PolyphonyMode::Legato;
	}
	if (text == "choke") {
		return PolyphonyMode::Choke;
	}
	return PolyphonyMode::Poly;
}

} // namespace deluge::instruments::classic
