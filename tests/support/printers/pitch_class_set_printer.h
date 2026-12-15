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

#include "music/musical_key.h"
#include "music/pitch_class_set.h"
#include "music/scales.h"

#include <ostream>
#include <variant>

/// @file
/// @brief Prints a set of notes, a built-in scale, a scale choice, a set of scales and a musical key in a failed
/// CppSpec comparison, alone or as fields
///        of a record that holds them.
///
/// CppSpec prints a value through `operator<<` when argument-dependent lookup finds one, and a type it cannot stream
/// as its address. The operator lives in the type's own namespace so that lookup finds it from inside CppSpec. Every
/// spec that compares the type includes this header: whether a type streams is decided once per type in a binary, so
/// a spec linked with others that print the same type must agree with them.
namespace deluge::music {

/// @brief Prints a set as chromatic note names from C, e.g. `PitchClassSet(C, E, F)`; a set does not name its root, so
/// the
///        names read as offsets from it.
/// @param os The stream to print to.
/// @param s The set.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const PitchClassSet& s) {
	static constexpr const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	os << "PitchClassSet(";
	const char* separator = "";
	for (int8_t note = 0; note < PitchClassSet::kSize; ++note) {
		if (s.contains(note)) {
			os << separator << kNames[note];
			separator = ", ";
		}
	}
	return os << ")";
}

/// @brief Prints a built-in scale by its stable id, e.g. `major`.
/// @param os The stream to print to.
/// @param id The scale.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, ScaleId id) {
	return os << built_in_scales().get(id).id;
}
/// @brief Prints the user scale as `user`.
inline std::ostream& operator<<(std::ostream& os, UserScale /*user*/) {
	return os << "user";
}
/// @brief Prints a scale choice as the preset's id or `user`.
inline std::ostream& operator<<(std::ostream& os, const ScaleChoice& choice) {
	std::visit([&os](const auto& c) { os << c; }, choice);
	return os;
}
/// @brief Prints a set of built-in scales as their ids, e.g. `ScaleSet(minor, blues)`.
inline std::ostream& operator<<(std::ostream& os, const ScaleSet& set) {
	os << "ScaleSet(";
	const char* separator = "";
	for (const ScaleId id : built_in_scales().ids()) {
		if (set.contains(id)) {
			os << separator << built_in_scales().get(id).id;
			separator = ", ";
		}
	}
	return os << ")";
}
/// @brief Prints a key as its root note and its mode's notes, e.g. `{root 0, mode PitchClassSet(C, D, E, F, G, A, B)}`.
/// @param os The stream to print to.
/// @param k The key.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const MusicalKey& k) {
	return os << "{root " << k.rootNote << ", mode " << k.modeNotes << "}";
}

} // namespace deluge::music
