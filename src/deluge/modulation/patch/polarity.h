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

#include <cstdint>
#include <string_view>

enum class Polarity : uint8_t {
	UNIPOLAR = 0, // Stored in flash settings: keep the value
	BIPOLAR = 1,  // Stored in flash settings: keep the value
	/// A unipolar cable read from a file saved before unipolar cables covered the knob's whole range ("unipolar").
	/// Only exists while loading: PatchCableSet::convertLegacyUnipolarCables() turns it into UNIPOLAR.
	UNIPOLAR_LEGACY = 2,
};

/// Parses a polarity from a file. "unipolar" is the old maths, so it reads as UNIPOLAR_LEGACY.
constexpr Polarity stringToPolarity(std::string_view string) {
	if (string == "unipolar2") {
		return Polarity::UNIPOLAR;
	}
	if (string == "unipolar") {
		return Polarity::UNIPOLAR_LEGACY;
	}
	return Polarity::BIPOLAR;
}

/// The polarity's name in files. Older firmware reads "unipolar2" as bipolar.
constexpr std::string_view polarityToFileString(Polarity polarity) {
	return polarity == Polarity::BIPOLAR ? "bipolar" : "unipolar2";
}

/// The polarity's name on the display
constexpr std::string_view polarityToString(Polarity polarity) {
	return polarity == Polarity::BIPOLAR ? "bipolar" : "unipolar";
}

/// The polarity's name on the 7-segment display
constexpr std::string_view polarityToStringShort(Polarity polarity) {
	return polarity == Polarity::BIPOLAR ? "BPLR" : "UPLR";
}
