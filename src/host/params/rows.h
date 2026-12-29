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

#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "plugin/types/param_mapping.h"
#include "plugin/types/plugin_id.h"

import std.compat;
import deluge.instruments.classic.params;

/// @file
/// @brief The rows of the runtime's param collections: a sound's patched and unpatched sets, a global effectable's
///        set, and the host's own spaces (MPE expression, MIDI, the arp, static params, patch cables). The runtime
///        numbers a param by its collection's kind and an index; these map that numbering onto the plugins' tables.

namespace deluge::host::params {

namespace classic = instruments::classic::params;

/// @brief The id of the MPE X axis (pitch bend) in the host's expression space, which numbers the axes X, Y, Z.
inline constexpr plugin::ParamId kExpressionPitchBend{0};

/// @brief The id of the MPE Y axis (slide, the mod wheel in mono expression) in the host's expression space.
inline constexpr plugin::ParamId kExpressionSlide{1};

/// @brief The id of the MPE Z axis (pressure) in the host's expression space.
inline constexpr plugin::ParamId kExpressionPressure{2};

/// @brief The id of the param at @p index of a @p kind collection, as the runtime numbers its collections: the
/// patched set through @c classic::param_id, an unpatched set (an unnamed one included) from @c
/// classic::kUnpatchedFirstId, and a host space (MPE expression, MIDI CC, the arp, a static param) by its own index.
/// @param kind  The runtime collection kind.
/// @param index The param's index in its collection.
/// @return The id, or nullopt for a patch cable, whose index is a packed word and no id, and for an index at or above
/// @c plugin::kCableDepthFlag, which no param has (a negative index cast to unsigned is one).
[[nodiscard]] constexpr std::optional<plugin::ParamId> runtime_param_id(plugin::ParamKind kind, uint32_t index) {
	if (index >= plugin::kCableDepthFlag) {
		return std::nullopt;
	}
	switch (kind) {
	case plugin::ParamKind::None:
	case plugin::ParamKind::UnpatchedSound:
	case plugin::ParamKind::UnpatchedGlobal:
		return plugin::ParamId{classic::kUnpatchedFirstId + index};
	case plugin::ParamKind::PatchCable:
		return std::nullopt;
	case plugin::ParamKind::Patched:
		if (index >= classic::kParamBlocks[0].count) {
			return plugin::ParamId{index};
		}
		return classic::param_id(
		    classic::RuntimeSlot{.set = classic::RuntimeSet::Patched, .index = static_cast<uint8_t>(index)});
	case plugin::ParamKind::Static:
	case plugin::ParamKind::Midi:
	case plugin::ParamKind::Expression:
	case plugin::ParamKind::Arp:
		break;
	}
	return plugin::ParamId{index};
}

/// @brief The table row of the param @p id in a @p kind collection: the instrument's rows for a sound's patched set
/// (looked up across the whole table) and its unpatched block, the host chain's rows for a global effectable's.
/// @param kind The runtime collection kind.
/// @param id   The param id, as @c runtime_param_id numbers it.
/// @return The row, or nullptr when the collection has no such param (a host space has no rows).
[[nodiscard]] constexpr const plugin::ParamInfo* param_row(plugin::ParamKind kind, plugin::ParamId id) {
	switch (kind) {
	case plugin::ParamKind::Patched:
		return plugin::find_param(classic::kParams, id);
	case plugin::ParamKind::None:
	case plugin::ParamKind::UnpatchedSound:
		return classic::kParamBlocks[1].contains(id) ? plugin::find_param(classic::kParams, id) : nullptr;
	case plugin::ParamKind::UnpatchedGlobal:
		return host::chains::kParamBlock.contains(id) ? plugin::find_param(host::chains::kParams, id) : nullptr;
	case plugin::ParamKind::Static:
	case plugin::ParamKind::Midi:
	case plugin::ParamKind::PatchCable:
	case plugin::ParamKind::Expression:
	case plugin::ParamKind::Arp:
		break;
	}
	return nullptr;
}

/// @brief The table row of the param at @p index of a @p kind collection. The tables keep each block's rows dense and
/// in id order, so the row is found at its id's position without a scan; an id off that layout is looked up.
/// @param kind  The runtime collection kind.
/// @param index The param's index in its collection.
/// @return The row, or nullptr when the collection has no such param.
[[nodiscard]] constexpr const plugin::ParamInfo* param_row_at(plugin::ParamKind kind, uint32_t index) {
	const std::optional<plugin::ParamId> id = runtime_param_id(kind, index);
	if (!id) {
		return nullptr;
	}
	std::span<const plugin::ParamInfo> table{classic::kParams};
	std::size_t at = index;
	switch (kind) {
	case plugin::ParamKind::Patched:
		at = id->value;
		break;
	case plugin::ParamKind::None:
	case plugin::ParamKind::UnpatchedSound:
		at += classic::kParamBlocks[0].count;
		break;
	case plugin::ParamKind::UnpatchedGlobal:
		table = host::chains::kParams;
		break;
	case plugin::ParamKind::Static:
	case plugin::ParamKind::Midi:
	case plugin::ParamKind::PatchCable:
	case plugin::ParamKind::Expression:
	case plugin::ParamKind::Arp:
		return nullptr;
	}
	if (at < table.size() && table[at].id == *id) {
		return &table[at];
	}
	return param_row(kind, *id);
}

/// @brief Is the param the stutter rate? A sound and a global effectable both have it, under their own kind.
/// @param kind The runtime collection kind.
/// @param id   The param id, as @c runtime_param_id numbers it.
/// @return True for the stutter rate of an unpatched set.
[[nodiscard]] constexpr bool is_stutter_rate(plugin::ParamKind kind, plugin::ParamId id) {
	return (kind == plugin::ParamKind::UnpatchedGlobal || kind == plugin::ParamKind::UnpatchedSound)
	       && id == host::chains::param::kStutterRate;
}

/// @brief Does the param's knob swing both ways around a middle value? Every patch cable's depth does, as does the
/// pitch-bend expression axis and any param whose row is flagged @c ParamFlag::Centred.
/// @param kind  The runtime collection kind.
/// @param index The param's index in its collection; a patch cable's packed word needs no id.
/// @return True for a bipolar param.
[[nodiscard]] constexpr bool is_bipolar_at(plugin::ParamKind kind, uint32_t index) {
	if (kind == plugin::ParamKind::PatchCable) {
		return true;
	}
	if (kind == plugin::ParamKind::Expression) {
		return runtime_param_id(kind, index) == kExpressionPitchBend;
	}
	const plugin::ParamInfo* row = param_row_at(kind, index);
	return row != nullptr && row->flags.has(plugin::ParamFlag::Centred);
}

/// @brief @c is_bipolar_at for the param @p id: the index @c runtime_param_id gives @p id in a @p kind collection.
/// @param kind The runtime collection kind.
/// @param id   The param id, as @c runtime_param_id numbers it.
/// @return True for a bipolar param.
[[nodiscard]] constexpr bool is_bipolar(plugin::ParamKind kind, plugin::ParamId id) {
	switch (kind) {
	case plugin::ParamKind::None:
	case plugin::ParamKind::UnpatchedSound:
	case plugin::ParamKind::UnpatchedGlobal:
		return id.value >= classic::kUnpatchedFirstId && is_bipolar_at(kind, id.value - classic::kUnpatchedFirstId);
	case plugin::ParamKind::PatchCable:
		return true;
	case plugin::ParamKind::Patched: {
		const std::optional<classic::RuntimeSlot> slot = classic::runtime_slot(id);
		return slot && slot->set == classic::RuntimeSet::Patched && is_bipolar_at(kind, slot->index);
	}
	case plugin::ParamKind::Static:
	case plugin::ParamKind::Midi:
	case plugin::ParamKind::Expression:
	case plugin::ParamKind::Arp:
		break;
	}
	return is_bipolar_at(kind, id.value);
}

/// @brief @c is_stutter_rate for the param at @p index of a @p kind collection.
/// @param kind  The runtime collection kind.
/// @param index The param's index in its collection.
/// @return True for the stutter rate of an unpatched set.
[[nodiscard]] constexpr bool is_stutter_rate_at(plugin::ParamKind kind, uint32_t index) {
	const std::optional<plugin::ParamId> id = runtime_param_id(kind, index);
	return id && is_stutter_rate(kind, *id);
}

/// @brief Whether a plugin's param table has the param @p id: the global effectable's host-chain table for it, the
/// instrument's table for any other plugin.
/// @param plugin The plugin whose params are asked.
/// @param id     The param id, in that plugin's numbering.
/// @return True when the table has the param.
[[nodiscard]] constexpr bool has_engine_param(plugin::PluginId plugin, plugin::ParamId id) {
	const std::span<const plugin::ParamInfo> table = plugin == plugin::kGlobalEffectable
	                                                     ? std::span<const plugin::ParamInfo>{host::chains::kParams}
	                                                     : std::span<const plugin::ParamInfo>{classic::kParams};
	return plugin::find_param(table, id) != nullptr;
}

} // namespace deluge::host::params
