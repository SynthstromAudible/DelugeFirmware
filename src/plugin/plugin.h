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

#include "plugin/types/plugin_id.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <concepts>
#include <cstdint>
#include <expected>

namespace deluge::plugin {

/// @brief Where a plugin plugs in: as a track's or kit row's instrument, or into an effect chain.
enum class PluginKind : uint8_t {
	Instrument,
	Effect,
};

/// @brief What a plugin is: its id, the version of its state, and its kind.
struct PluginDescriptor {
	PluginId id;
	uint32_t version{1}; ///< raised when the state's meaning changes; decode reads every older version
	PluginKind kind{PluginKind::Instrument};
};

/// @brief What a plugin's codec needs from the song it is in.
struct CodecContext {
	/// The song's input tick magnitude: sync values are stored relative to it (see sync_level_to_file).
	int32_t input_tick_magnitude{1};
};

/// @brief Why a plugin could not read its state.
enum class StateError : uint8_t {
	NotAMap,        ///< the state's node is not a Map
	DuplicateRange, ///< two key-split ranges of one source cover up to the same note
	LegacyForm,     ///< a form the firmware no longer reads, which tools/deluge-upgrade converts
	BadValue,       ///< a value the plugin cannot take: a name it does not know, or a routing it refuses
};

/// @brief A plugin whose state the host stores as a Value: a descriptor, a state type, and a codec that writes the
/// state's entries in file order and reads them back, keeping any value the Value lacks.
template <class E>
concept instrument_plugin =
    requires(const E::State& in, E::State& out, const serialization::Value& value, const CodecContext& context) {
	    { E::descriptor() } -> std::same_as<PluginDescriptor>;
	    { E::encode(in, context) } -> std::same_as<serialization::Value>;
	    { E::decode(value, out, context) } -> std::same_as<std::expected<void, StateError>>;
    };

} // namespace deluge::plugin
