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

/// @file
/// @brief The serialization list's cases: a MIDI settings document decoded on the tree backend (parse_json, then the
/// schema walk over the tree) and on the streaming backend (the walk over a JsonReader), n decodes a block, so cycles
/// per sample are cycles per decode.
/// @details The documents are written once, by the codec's own encoders, into a buffer in on-chip SRAM: a mappings
/// file of 64 bindings over three devices' channels, and a device file. The serialization code runs from SDRAM, as it
/// does in the firmware, and each decode allocates its record from the app's heap as a load does.

import std.compat;

namespace deluge::bench {

/// @brief Which MIDI settings document a case decodes.
enum class SettingsFile : uint8_t {
	Mappings, ///< SETTINGS/MIDI/Mappings/<name>.json: 64 bindings.
	Device,   ///< SETTINGS/MIDI/Devices/<name>.json: one device's connection, zones and mappings stack.
};

/// @brief Which backend a case decodes on.
enum class SettingsBackend : uint8_t {
	Tree,   ///< parse_json into a tree, then the walk over the tree.
	Stream, ///< the walk over a JsonReader on the text.
};

/// @brief The document @p file's cases decode, written on first use.
[[nodiscard]] std::string_view settings_document(SettingsFile file);

/// @brief Decodes the document @p F on backend @p B.
template <SettingsFile F, SettingsBackend B>
class SettingsDecodeCase {
public:
	/// @brief Writes the document, the first time any case asks for it.
	/// @param n Block size, in decodes.
	void setup(std::size_t n);
	/// @brief Decodes the document @p n times.
	/// @param n Block size, in decodes.
	void block(std::size_t n);
	/// @brief The last decode's record written back out: the document itself when the decode is right; empty when no
	/// decode has run or the last failed.
	[[nodiscard]] std::string last_decoded() const;
};

} // namespace deluge::bench
