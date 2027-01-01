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

#include "model/project_bridge/song_serialization.h"
#include "base/error.h"
#include "io/midi/mapping_index.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "model/baselines.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/baseline_codec.h"
#include "model/project_bridge/chain_bridge.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/arrangement.h"
#include "project/arrangement_codec.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/codec.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/midi_device_ref.h"
#include "project/param_codec.h"
#include "project/reverb_settings.h"
#include "project/song_codec.h"
#include "project/song_settings.h"
#include "project/transport.h"
#include "serialization/tree.h"
#include "storage/storage_manager.h" // Serializer / Deserializer
#include "storage/value_tree_deserializer.h"

import std.compat;
import deluge.music.core;
import deluge.serialization.version;

// Transitional, removed by B: the song's legacy load and save go through Value trees until B.

namespace deluge::bridge {

using namespace deluge::project;

void saveSong(::Song& song, Serializer& out) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // a save captures the runtime into the records: no history holds it
	{
		ActiveWriterScope scope(out); // the song's nested writers (outputs, drums) write through `out` too
		// A song saves its param layers: each track's baselines, and each clip's lanes as offsets from them
		struct Layers {
			Serializer& out;
			explicit Layers(Serializer& writer) : out{writer} { out.setWritesLayers(true); }
			~Layers() { out.setWritesLayers(false); }
			Layers(const Layers&) = delete;
			Layers& operator=(const Layers&) = delete;
		} layers{out};
		song.writeToFile(out);
	}
	refreshControls(song); // each record holds the knobs it saved
}

namespace {

/// The song's tags the model decodes; Song::readFromFile skips them.
constexpr std::array<std::string_view, 13> kDecodedSongTags{
    "paramLayers", "timePerTimerTick", "timerTickFraction", "inputTickMagnitude",
    "swingAmount", "swingInterval",    "rootNote",          "modeNotes",
    "key",         "scales",           "sections",          "sessionMacros",
    "reverb",
};

/// Points the session macros at the clips and outputs the song holds, as reading them does: an id the song does
/// not hold names nothing, a position names the session clip or output at that position, and a macro left naming
/// nothing it needs does nothing.
void resolveMacros(Arrangement& arrangement, const LegacyMacroTargets& legacy, ::Song& song) {
	for (size_t y = 0; y < arrangement.session_macros.size(); y++) {
		SessionMacro& m = arrangement.session_macros[y];
		if (m.clip_id && song.clipForId(*m.clip_id) == nullptr) {
			m.clip_id.reset();
		}
		if (m.output_id && song.outputForId(*m.output_id) == nullptr) {
			m.output_id.reset();
		}
		if (auto index = legacy.clip_index[y]) {
			if (*index >= 0 && *index < std::ssize(song.live.clips.session_clips)) {
				m.clip_id = song.live.clips.session_clips[*index]->id();
			}
		}
		if (auto index = legacy.output_index[y]) {
			Output* output = song.live.media.first_output;
			for (int32_t i = *index; output != nullptr && i > 0; i--) {
				output = output->next;
			}
			if (output != nullptr && *index >= 0) {
				m.output_id = song.outputIdFor(*output);
			}
		}
		if ((m.kind == SessionMacroKind::CLIP_LAUNCH && !m.clip_id)
		    || (m.kind == SessionMacroKind::OUTPUT_CYCLE && !m.output_id)) {
			m.kind = SessionMacroKind::NO_MACRO;
		}
	}
}

/// Makes the device list know every hosted device a section's launch command names, and records the reference as the
/// list then holds it, as reading a device reference does.
void registerSectionDevices(MappingTable& mappings, const MappingTable::Noted& by) {
	std::vector<Mapping> registered;
	for (const Mapping& entry : mappings.entries()) {
		const std::optional<MidiDeviceRef>& device = entry.source.device;
		const auto* downstream = device ? std::get_if<deluge::project::MidiUsbDownstream>(&*device) : nullptr;
		if (!std::holds_alternative<SectionLaunchTarget>(entry.target) || downstream == nullptr) {
			continue;
		}
		Mapping now = entry;
		std::string name = downstream->name;
		if (deluge::midi::Device* cable = MIDIDeviceManager::getOrCreateHostedPortFromDetails(
		        &name, downstream->vendor_id, downstream->product_id, downstream->port)) {
			now.source.device = reference_of(*cable, !downstream->port);
		}
		else {
			now.source.device.reset();
		}
		registered.push_back(std::move(now));
	}
	// A section holds one command, so learning one in place of another keeps its place in the table.
	for (Mapping& entry : registered) {
		mappings.learn(std::move(entry), by);
	}
}

/// Whether @p songNode, read by @p in, is a song #5425's firmware saved: XML whose earliest compatible firmware is
/// c1.4.0 or later.
bool isUpstreamLayeredSong(Deserializer& in, const deluge::serialization::Value& songNode) {
	const storage::ValueTreeDeserializer* tree = in.asTreeReader();
	if (tree == nullptr || tree->format() != storage::SourceFormat::Xml) {
		return false;
	}
	const std::string* earliest = deluge::serialization::text_of(songNode.find("earliestCompatibleFirmware"));
	return earliest != nullptr
	       && serialization::version::FirmwareVersion::parse(*earliest) >= deluge::project::kUpstreamLayersFirmware;
}

} // namespace

bool isDecodedSongTag(char const* tagName) {
	return std::ranges::find(kDecodedSongTags, std::string_view{tagName}) != kDecodedSongTags.end();
}

Error loadSong(::Song& song, Deserializer& in) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // a read: no history holds it
	const deluge::storage::ValueTreeDeserializer& tree = deluge::storage::treeReaderOf(in);
	const deluge::serialization::Value* songNode = tree.currentValue();
	if (songNode == nullptr || !songNode->is_map()) {
		return Error::FILE_CORRUPTED;
	}
	DecodeContext context = decode_context(*songNode);

	// The tempo starts from the default tick length when the file gives none.
	deluge::project::SongSettings settings = song.settings();
	Transport transport = deluge::project::transport_of(settings);
	transport.samples_per_timer_tick_big = uint64_t{1} << 32;
	(void)decode(*songNode, transport);
	settings.clock_scale = transport.inside_world_tick_magnitude;
	// The song's sync values are relative to its own magnitude: the file's, or the new song's when the file gives none.
	context.input_tick_magnitude = settings.input_tick_magnitude();
	(void)decode(*songNode, settings.groove, context);
	// Main's XML holds the key in its own shape; JSON is next's. The disabled presets are the settings'.
	const deluge::project::SongSource source = tree.format() == deluge::storage::SourceFormat::Xml
	                                               ? deluge::project::SongSource::MainXml
	                                               : deluge::project::SongSource::NextJson;
	song.project.scale.disabled_scales = settings.disabled_scales;
	(void)decode(*songNode, source, deluge::music::built_in_scales(), song.project.scale);
	settings.disabled_scales = std::exchange(song.project.scale.disabled_scales, {});
	// A song saved before the reverb had a choice of algorithm plays freeverb, even with no reverb element at all.
	settings.reverb.model = deluge::project::ReverbModel::FREEVERB;
	if (const deluge::serialization::Value* reverb = songNode->find("reverb")) {
		(void)decode(*reverb, settings.reverb, context);
	}
	*song.project.settings.write(deluge::edits::sink<deluge::project::SongSettingsRecord>(song.project)) =
	    std::move(settings);
	for (Section& section : song.project.arrangement.sections) {
		section = Section{};
	}
	for (SessionMacro& macro : song.project.arrangement.session_macros) {
		macro.kind = SessionMacroKind::NO_MACRO;
	}
	song.project.mappings = MappingTable{};
	LegacyMacroTargets legacy;
	(void)decode(*songNode, song.project.arrangement, song.project.mappings, &legacy);
	registerSectionDevices(song.project.mappings, deluge::edits::sink<deluge::project::MappingRecords>(song.project));

	// A song saving param layers holds each track's baselines and each lane as its offset from them
	std::optional<LayeredRead> layers;
	// From paramLayers 2 a clip plays the routes it lacks at its owner's baselines; before, it played without them
	const deluge::serialization::Value* stamp = songNode->find("paramLayers");
	const bool lackingRoutesFollow = deluge::project::lacking_routes_follow(stamp);
	if (stamp != nullptr) {
		layers.emplace();
	}
	else if (isUpstreamLayeredSong(in, *songNode)) {
		layers.emplace(LayeredRead{.form = LayeredRead::LaneForm::Absolute});
	}
	struct Layered {
		Deserializer& in;
		Layered(Deserializer& reader, LayeredRead* read) : in{reader} { in.setLayeredRead(read); }
		~Layered() { in.setLayeredRead(nullptr); }
		Layered(const Layered&) = delete;
		Layered& operator=(const Layered&) = delete;
	} layered{in, layers ? &*layers : nullptr};
	const Error error = song.readFromFile(in, transport.samples_per_timer_tick_big);
	if (error != Error::NONE) {
		return error;
	}
	seed_tracks_from_list(song); // the records' tracks are the read list's, before any write the list follows
	if (layers && layers->failure != Error::NONE) {
		return layers->failure;
	}
	resolveMacros(song.project.arrangement, legacy, song);
	// The song's macros are its own record: the read's go there, leaving the arrangement's empty
	song.project.session_macros.write(deluge::edits::sink<deluge::project::SessionMacrosRecord>(song.project))->slots =
	    std::exchange(song.project.arrangement.session_macros, {});
	recordLoadedMappings(song);
	deluge::midi::rebuildMappingIndex(song); // a song loaded as the current one; any other is indexed once current
	refreshControls(song);
	refresh_topology(song);
	if (layers) {
		const bool absolute = layers->form == LayeredRead::LaneForm::Absolute;
		const auto named = installBaselines(song, *layers);
		frame_all_by_owner(song);
		if (absolute) {
			// A baseline #5425's tables leave out is the first bound set's value (a route or CC a table it holds
			// leaves out, 0); then each lane, read as its clip value, becomes its offset from its owner's baseline
			project::take_baselines(song.project, named, depthOfCableWord, ownerNamesParam, deluge::edits::recorder());
		}
		song.takeSongBaselines();
		if (!lackingRoutesFollow) {
			project::pin_lacking_routes(song.project, depthOfCableWord, cableWordIdOf, deluge::edits::recorder());
		}
		deluge::model::follow_all_baselines(song);
		return Error::NONE;
	}
	// Each owner's baselines come from its lanes as read; from here its lanes are offsets from them
	frame_all_by_owner(song);
	project::take_baselines(song.project, {}, depthOfCableWord, ownerNamesParam, deluge::edits::recorder());
	song.takeSongBaselines();
	project::pin_lacking_routes(song.project, depthOfCableWord, cableWordIdOf, deluge::edits::recorder());
	deluge::model::follow_all_baselines(song);
	return Error::NONE;
}

} // namespace deluge::bridge
