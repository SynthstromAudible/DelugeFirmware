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

#include "project/arrangement.h"
#include "project/codec.h"
#include "project/mapping_table.h"

import std.compat;
import deluge.serialization.value;

namespace deluge::project {

/// @brief The clips and outputs a pre-id file's session macros name by position, per macro slot. The model cannot
/// resolve a position, so decode reports them for the host to resolve once its clips and outputs exist.
struct LegacyMacroTargets {
	std::array<std::optional<int32_t>, 8> clip_index;
	std::array<std::optional<int32_t>, 8> output_index;
};

/// @brief The `sections` list: every section, with its launch command from @p mappings and the command's device.
/// @param arrangement The arrangement to encode.
/// @param mappings    The song's bindings, holding the launch commands.
/// @return The `sections` array value.
[[nodiscard]] serialization::Value encode_sections(const Arrangement& arrangement, const MappingTable& mappings);

/// @brief The `sessionMacros` list, up to the last macro that does something; empty when none does.
/// @param macros The session macro slots to encode.
/// @return The `sessionMacros` array value.
[[nodiscard]] serialization::Value encode_macros(std::span<const SessionMacro, kSessionMacroSlots> macros);

/// @brief As encode_macros(std::span<const SessionMacro, kSessionMacroSlots>), for a document's arrangement.
[[nodiscard]] inline serialization::Value encode_macros(const Arrangement& arrangement) {
	return encode_macros(arrangement.session_macros);
}

/// @brief Read the song's `sections` and `sessionMacros`: each section's launch command into @p mappings. A macro
/// names its clip and output by the id the file holds (the host checks the song holds them); a positional target goes
/// to @p legacy if given, keeping the macro.
/// @param song The song map to read.
/// @param arrangement The arrangement to fill.
/// @param mappings Receives the sections' launch commands.
/// @param legacy Receives positional macro targets from pre-id files; may be null.
/// @return Nothing on success; LoadError::NOT_A_MAP if @p song is not a map.
[[nodiscard]] std::expected<void, LoadError> decode(const serialization::Value& song, Arrangement& arrangement,
                                                    MappingTable& mappings, LegacyMacroTargets* legacy = nullptr);

} // namespace deluge::project
