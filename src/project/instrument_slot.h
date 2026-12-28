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

#include "plugin/state_handle.h"
#include "plugin/types/param.h"
#include "project/param_automation.h"
#include "serialization/firmware_version.h"
#include "serialization/schema/extras.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
import deluge.serialization.value;

import std.compat;
import deluge.base.numeric.int_limits;

namespace deluge::project {

/// @brief Where a sound's output goes outside its instrument: its send to the song's sidechain and its MIDI output. The
/// host routes them, as a plugin host routes a plugin's output ports and note output.
struct SoundRouting {
	/// The whole level, the most a send can be: what the sample preview and a kick one-shot send.
	static constexpr int32_t kFullSend = base::numeric::kMaxOf<int32_t>;
	/// The file's word for no channel and no note.
	static constexpr uint8_t kNone = 255;

	int32_t side_chain_send{0};          ///< the send to the song's sidechain: 0 (none) to kFullSend
	std::optional<uint8_t> midi_channel; ///< the MIDI channel its notes go out on, 0–15; none sends nothing
	/// The note a kit row's notes go out as, each moved from it as far as it is from the row's own; none sends each
	/// note as it plays.
	std::optional<uint8_t> midi_note;
	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;
	bool operator==(const SoundRouting&) const = default;
};

/// @brief The instrument a synth track or a sound kit row plays: which plugin, and its state, which the model holds
/// without knowing its type. The sound playing it binds to that state.
struct InstrumentSlot {
	std::string plugin;        ///< the plugin's id, e.g. "deluge.instrument"
	plugin::StateHandle state; ///< the plugin's state
	SoundRouting routing;      ///< where the sound playing it sends its output beyond the instrument
	/// The song's input tick magnitude when the slot was filled: the context an edit reads and writes its sync levels
	/// in.
	int32_t tick_magnitude{1};
	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;
	bool operator==(const InstrumentSlot&) const = default;
	/// @return The bytes a copy of the slot allocates: the plugin's state, and the plugin id beyond its own storage.
	[[nodiscard]] std::size_t heap_bytes() const {
		return state.heap_bytes() + (plugin.capacity() > sizeof(std::string) ? plugin.capacity() : 0);
	}
};

/// @brief How the model reads and writes a sound element's instrument without understanding it: the host supplies it.
struct InstrumentCodec {
	/// The instrument a sound element holds, its sync levels relative to @p tick_magnitude, read as @p firmware wrote
	/// it (a file older than a rule's version is read by that rule).
	plugin::StateHandle (*decode)(const serialization::Value& element, int32_t tick_magnitude,
	                              const FirmwareVersion& firmware) = nullptr;
	/// Writes @p state's entries into @p element, in the order a sound element holds them, its sync levels relative to
	/// @p tick_magnitude. The slot's routing is the model's, which it writes beside them.
	void (*encode)(const plugin::StateHandle& state, serialization::Value& element, int32_t tick_magnitude) = nullptr;
	/// Writes @p state's node entries (a record) in stream, its sync levels relative to @p tick_magnitude.
	void (*write_entries)(const plugin::StateHandle& state, serialization::schema::Writer& out,
	                      int32_t tick_magnitude) = nullptr;
	/// The instrument a node's entries hold, read in stream onto a new sound's state, its sync levels relative to
	/// @p tick_magnitude; or why the entries could not be read and where.
	std::expected<plugin::StateHandle, serialization::schema::LoadError> (*read_entries)(
	    serialization::schema::Reader& in, int32_t tick_magnitude, serialization::schema::WalkContext& walk) = nullptr;
	/// The lanes of the cable depths a `patchCables` node (its first argument) holds, their automation read up to the
	/// bound in ticks (its second); a cable whose depth has no id has none.
	std::vector<DocCableDepth> (*decode_cable_depths)(const serialization::Value& patchCables, int32_t up_to) = nullptr;
	/// The cables a `patchCables` node (its first argument) holds, as a set's cable list keeps them: each by the id
	/// cable_of_depth gives its depth, and its polarity, their amounts read up to the bound in ticks (its second) to
	/// judge which hold something.
	std::vector<DocCable> (*decode_cable_list)(const serialization::Value& patch_cables, int32_t up_to) = nullptr;
	/// The depth of the cable a set's cable list names by its argument (CableDepthOf); unset, the list names it by its
	/// depth.
	plugin::ParamId (*depth_of_cable)(plugin::ParamId cable) = nullptr;
	/// The id a set's cable list names the cable of a depth (its argument) by: the inverse of depth_of_cable.
	plugin::ParamId (*cable_of_depth)(plugin::ParamId depth) = nullptr;
	/// A route's key in a baseline table: its destination, then its sources from the destination outward, joined by
	/// `.`; empty for a depth that is no route.
	std::string (*route_key)(plugin::ParamId depth) = nullptr;
	/// The depth the route key (its argument) names, or nullopt.
	std::optional<plugin::ParamId> (*route_of_key)(std::string_view key) = nullptr;
	/// The `patchCables` array a layered element holds for a set's cables: each cable's depth id, polarity and depth
	/// lane as written, in step (classic::encode_cable_list); empty for no cables.
	serialization::Value (*encode_cable_list)(std::span<const plugin::ParamId> depths,
	                                          std::span<const uint8_t> polarities,
	                                          std::span<const serialization::Value> amounts) = nullptr;
	/// Whether a target (a param or a cable depth) is live in the configuration the state holds: a save writes only the
	/// live ones. Unset, every target is.
	bool (*target_is_live)(const plugin::StateHandle& state, plugin::ParamId target) = nullptr;
};

/// @brief Which slot a setting names: a synth track's, by its output's id, or a sound kit row's, by its drum's id.
struct SlotAddress {
	enum class Kind : uint8_t { OUTPUT, DRUM };
	Kind kind{Kind::OUTPUT};
	uint32_t id{0};
	bool operator==(const SlotAddress&) const = default;
};

} // namespace deluge::project
