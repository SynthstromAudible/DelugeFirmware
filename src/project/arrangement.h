/*
 * Copyright © 2024 Synthstrom Audible Limited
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

import deluge.serialization.schema;
import std.compat;

namespace deluge::project {

/// @brief The number of launchable sections a song has.
inline constexpr int32_t kMaxNumSections = 24;

/// @brief A launchable song section: how many times it repeats. Its MIDI-learned launch command is a binding of the
/// song's MappingTable.
struct Section {
	int16_t num_repetitions{0};

	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;
	bool operator==(const Section&) const = default;
};

/// @brief What one of the assignable session macros does when triggered.
enum class SessionMacroKind : int8_t {
	NO_MACRO = 0,
	CLIP_LAUNCH,
	OUTPUT_CYCLE,
	SECTION,
	NUM_KINDS,
};

/// @brief One assignable session macro: its kind plus the clip, output and section it targets. The clip and output are
/// named by their stable song ids, so a macro survives reordering; empty means no target.
struct SessionMacro {
	SessionMacroKind kind{SessionMacroKind::NO_MACRO};
	std::optional<uint32_t> clip_id;
	std::optional<uint32_t> output_id;
	uint8_t section{0};

	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;
	bool operator==(const SessionMacro&) const = default;
};

/// @brief How many assignable session macros a song has.
inline constexpr std::size_t kSessionMacroSlots = 8;

/// @brief A song's session macro table, as one record with a part per slot: an undo puts back each slot its step
///        changed, and two steps that change different slots never clash.
struct SessionMacros {
	std::array<SessionMacro, kSessionMacroSlots> slots{};
	bool operator==(const SessionMacros&) const = default;

	auto parts() {
		return std::apply([](auto&... slot) { return std::tie(slot...); }, slots);
	}
	[[nodiscard]] auto parts() const {
		return std::apply([](const auto&... slot) { return std::tie(slot...); }, slots);
	}
};

/// @brief Song arrangement structure, as a document holds it: the launch sections and the assignable session macros.
///
/// A component of deluge::project::Song, whose session macros are its own record (Song::session_macros): a read
/// decodes them here, then hands them over, leaving these empty.
struct Arrangement {
	std::array<Section, kMaxNumSections> sections{};
	std::array<SessionMacro, kSessionMacroSlots> session_macros{};

	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;
	bool operator==(const Arrangement&) const = default;
};

} // namespace deluge::project
