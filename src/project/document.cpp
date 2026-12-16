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

#include "project/document.h"
#include "music/scales.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/plugin_id.h"
#include "project/arrangement.h"
#include "project/arrangement_codec.h"
#include "project/codec.h"
#include "project/controller_mapping.h"
#include "project/doc_clip.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/drum_type.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/main_keys.h"

#include "project/preset_document.h"

#include "project/audio_input.h"
#include "project/sequence_direction.h"
#include "project/sound_routing_codec.h"

#include "base/panic.h"
#include "project/arp_codec.h"
#include "project/controls_codec.h"
#include "project/mapping_codec.h"
#include "project/song_codec.h"
#include "project/structure_codec.h"
#include "serialization/firmware_version.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::project {

using serialization::children;
using serialization::elements_named;
using serialization::int_of;
using serialization::NamedChild;
using serialization::Value;

namespace {

/// Whether an output @p element runs a host chain of effects: a kit or an audio track.
bool has_chain(std::string_view element) {
	return element == "kit" || element == "audioTrack";
}

/// The naming of the plugin whose params the controls of a @p element (`sound`, `kit`, `audioTrack`, `song`) point
/// at, or nullptr when that element has no controls or @p plugins has no naming for its plugin.
const deluge::plugin::ParamNaming* naming_of(std::string_view element, const CodecPlugins& plugins) {
	if (element == "sound") {
		return deluge::plugin::naming_for(plugins.namings, deluge::plugin::kDelugeInstrument);
	}
	if (element == "kit" || element == "audioTrack" || element == "song") {
		return deluge::plugin::naming_for(plugins.namings, deluge::plugin::kGlobalEffectable);
	}
	return nullptr;
}

/// Whether an output @p element is an instrument, which has a MIDI input: anything but an audio track.
bool has_input(std::string_view element) {
	return element != "audioTrack";
}

bool is_clip_element(std::string_view name) {
	return name == "instrumentClip" || name == "track" || name == "audioClip";
}

bool is_output_element(std::string_view name) {
	return name == "sound" || name == "kit" || name == "audioTrack" || name == "midi" || name == "midiChannel"
	       || name == "mpeZone" || name == "cvChannel";
}

bool is_drum_element(std::string_view name) {
	return name == "sound" || name == "sample" || name == "synth" || name == "midiOutput" || name == "gateOutput";
}

/// The first of @p names that @p song holds.
const Value* first_of(const Value& song, std::initializer_list<std::string_view> names) {
	for (std::string_view name : names) {
		if (const Value* found = song.find(name)) {
			return found;
		}
	}
	return nullptr;
}

/// Gives elements without an id the next id after the largest of their kind, in the order they are asked for.
class IdMinter {
public:
	void see(const Value& element) {
		if (auto id = int_of(element.find("id"))) {
			next_ = std::max(next_, static_cast<uint32_t>(*id) + 1);
		}
	}
	uint32_t id_of(const Value& element) {
		if (auto id = int_of(element.find("id"))) {
			return static_cast<uint32_t>(*id);
		}
		return next_++;
	}

private:
	uint32_t next_{1};
};

std::vector<NamedChild> clip_list(const Value& song, std::initializer_list<std::string_view> names) {
	const Value* list = first_of(song, names);
	return list != nullptr ? children(*list) : std::vector<NamedChild>{};
}

/// Copies every entry of the Map @p from to the end of @p to. In a debug build, a key @p to already holds freezes: two
/// owners would each write it, and a decode keeps both.
void append_entries(Value& to, const Value& from) {
#if !defined(NDEBUG)
	for (const auto& entry : from.entries()) {
		if (to.find(entry.first) != nullptr) {
			FREEZE_WITH_ERROR("E466");
		}
	}
#endif
	for (const auto& [key, value] : from.entries()) {
		to.set(key, value);
	}
}

Value boxed(std::string_view name, Value element) {
	auto box = Value::makeMap();
	box.set(std::string(name), std::move(element));
	return box;
}

/// Lets the minters see the ids @p output and its drums hold, so the ids they mint pass every one of them.
void see_output(const Value& output, IdMinter& outputIds, IdMinter& drumIds) {
	outputIds.see(output);
	if (const Value* sources = output.find("soundSources")) {
		for (const NamedChild& drum : children(*sources)) {
			if (is_drum_element(drum.name) && drum.node->isMap()) {
				drumIds.see(*drum.node);
			}
		}
	}
}

/// The output @p output as the records of @p document: its entry, its record, a kit's drums, and its mappings. Ids
/// come from the minters, which have already seen every element's id.
/// @tparam Document A SongDocument or a PresetDocument: each holds outputs, their order, drums and mappings.
/// @return An audio track's `outputRecordingIndex` when its input is a specific track, which the song resolves to an
///         id once every output is read; nullopt otherwise.
template <typename Document>
std::optional<int64_t> decode_output(const NamedChild& output, Document& document, IdMinter& outputIds,
                                     IdMinter& drumIds, int32_t magnitude, const FirmwareVersion& firmware,
                                     const CodecPlugins& plugins) {
	SongDocument::OutputEntry entry{
	    .id = outputIds.id_of(*output.node), .element = std::string(output.name), .drums = {}};
	DocOutput& record = document.outputs[entry.id] = new_output(output.name);
	(void)decode_identity(*output.node, output.name, record);
	// The source is read only for a track whose channel is a specific track: the file writes an index either way.
	std::optional<int64_t> recordingIndex;
	if (auto index = int_of(output.node->find("outputRecordingIndex"));
	    index && output.name == "audioTrack" && record.audio->input_channel == kInputChannelSpecificTrack) {
		recordingIndex = *index;
	}
	if (output.name == "sound") {
		if (plugins.instruments.decode != nullptr) {
			record.instrument.write() =
			    InstrumentSlot{.plugin = std::string(deluge::plugin::kDelugeInstrument.name),
			                   .state = plugins.instruments.decode(*output.node, magnitude, firmware),
			                   .routing = decode_routing(*output.node),
			                   .tick_magnitude = magnitude,
			                   .extras = {}};
		}
		if (const Value* arp = output.node->find("arpeggiator")) {
			// A sound's element holds the arp's sync level relative to the song's tick magnitude.
			decode(*arp, record.arp.write().emplace(new_arp_record(magnitude)), std::optional<int32_t>{magnitude});
		}
	}
	if (const deluge::plugin::ParamNaming* naming = naming_of(output.name, plugins)) {
		record.controls.write() = decode_controls(*output.node, *naming);
		decode_mappings(*output.node, ControlsAddress{ControlsAddress::Kind::OUTPUT, entry.id}, document.mappings,
		                naming);
	}
	if (has_input(output.name)) {
		decode_mappings(*output.node, TrackOwner{entry.id, output.name == "kit"}, document.mappings);
	}
	if (has_chain(output.name) && plugins.chains.decode != nullptr) {
		record.effects.write() = plugins.chains.decode(*output.node, ChainHome::TRACK, magnitude);
	}
	if (const Value* sources = output.node->find("soundSources")) {
		for (const NamedChild& drum : children(*sources)) {
			if (!is_drum_element(drum.name) || !drum.node->isMap()) {
				continue;
			}
			const uint32_t id = drumIds.id_of(*drum.node);
			DocDrum& drumRecord = document.drums[id];
			(void)decode_identity(*drum.node, drum.name, drumRecord);
			keep_main_keys(*drum.node, MainKeyHome::Drum, drumRecord.extras);
			// Every kit row has an arp, a new row's when its element holds none.
			drumRecord.arp = new_arp_record(magnitude);
			if (const Value* arp = drum.node->find("arpeggiator")) {
				// A sound's element holds the arp's sync level relative to the song's tick magnitude.
				decode(*arp, *drumRecord.arp,
				       drumRecord.drum_type == DrumType::SOUND ? std::optional<int32_t>{magnitude} : std::nullopt);
			}
			if (drumRecord.drum_type == DrumType::SOUND) {
				if (plugins.instruments.decode != nullptr) {
					drumRecord.instrument =
					    InstrumentSlot{.plugin = std::string(deluge::plugin::kDelugeInstrument.name),
					                   .state = plugins.instruments.decode(*drum.node, magnitude, firmware),
					                   .routing = decode_routing(*drum.node),
					                   .tick_magnitude = magnitude,
					                   .extras = {}};
				}
				if (const deluge::plugin::ParamNaming* naming = naming_of("sound", plugins)) {
					drumRecord.controls = decode_controls(*drum.node, *naming);
					decode_mappings(*drum.node, ControlsAddress{ControlsAddress::Kind::DRUM, id}, document.mappings,
					                naming);
				}
			}
			decode_mappings(*drum.node, DrumOwner{id}, document.mappings);
			entry.drums.push_back({.id = id, .element = std::string(drum_element(document.drums[id].drum_type))});
		}
		// The file names the selected row by its place among the drums
		if (auto index = int_of(output.node->find("selectedDrumIndex"));
		    index && *index >= 0 && *index < std::ssize(entry.drums)) {
			record.selected_drum = entry.drums[static_cast<size_t>(*index)].id;
		}
	}
	document.output_order.push_back(std::move(entry));
	return recordingIndex;
}

/// The ids a song's elements take: what the file gives, the rest minted after the largest of their kind.
struct SongIds {
	IdMinter clips;
	IdMinter outputs;
	IdMinter drums;
};

/// Sees the ids @p clip_lists' clips and @p outputs (and their drums) give, before any is minted.
void see_ids(std::initializer_list<const std::vector<NamedChild>*> clip_lists, const std::vector<NamedChild>& outputs,
             SongIds& ids) {
	for (const std::vector<NamedChild>* list : clip_lists) {
		for (const NamedChild& clip : *list) {
			if (is_clip_element(clip.name) && clip.node->isMap()) {
				ids.clips.see(*clip.node);
			}
		}
	}
	for (const NamedChild& output : outputs) {
		if (is_output_element(output.name) && output.node->isMap()) {
			see_output(*output.node, ids.outputs, ids.drums);
		}
	}
}

/// Reads the song's outputs into @p document; an audio track that records from another, which the file names by its
/// place, holds the other's id.
void decode_outputs(const std::vector<NamedChild>& outputs, SongIds& ids, int32_t magnitude,
                    const FirmwareVersion& firmware, const CodecPlugins& plugins, SongDocument& document) {
	std::vector<std::pair<uint32_t, int64_t>> recordingFrom; ///< an audio track's id, and its source's index
	for (const NamedChild& output : outputs) {
		if (!is_output_element(output.name) || !output.node->isMap()) {
			continue;
		}
		if (auto index = decode_output(output, document, ids.outputs, ids.drums, magnitude, firmware, plugins)) {
			recordingFrom.emplace_back(document.output_order.back().id, *index);
		}
	}
	for (const auto& [id, index] : recordingFrom) {
		if (index >= 0 && index < std::ssize(document.output_order)) {
			document.outputs.at(id).audio.write().recording_from_output_id = document.output_order[index].id;
		}
	}
}

/// Reads one clip element, a map, into @p document. It is a kit clip when a row has no `y` or it holds kit params.
void decode_clip(const NamedChild& clip, bool arrangement_only, IdMinter& clip_ids, const DecodeContext& context,
                 SongDocument& document) {
	SongDocument::ClipEntry entry{.id = clip_ids.id_of(*clip.node),
	                              .audio = clip.name == "audioClip",
	                              .in_kit = false,
	                              .arrangement_only = arrangement_only};
	// A second clip with the same id decodes onto the first, as it always has
	DocClip& record = document.clips[entry.id];
	if (!decode(*clip.node, record) || (entry.audio && !decode(*clip.node, document.audio_clips[entry.id]))) {
		return; // only an element that is no map fails, and the song passes maps only
	}
	decode_mappings(*clip.node, ClipOwner{entry.id}, document.mappings);
	const Value* sync = clip.node->find("isSyncScaleClip");
	if (sync == nullptr) {
		sync = clip.node->find("isSyncScaleTrack");
	}
	if (auto scaling = int_of(sync); scaling && *scaling != 0) {
		document.transport.sync_scaling_clip_id = entry.id;
	}
	if (const Value* rows = clip.node->find("noteRows")) {
		int32_t minY = -32768;
		bool everyRowHasY = true;
		for (const Value* row : elements_named(*rows, "noteRow")) {
			DocNoteRow& docRow = record.note_rows.emplace_back();
			docRow.y = -32768; // a new row's place, before the file or the rows above it move it
			docRow.sequence_direction = SequenceDirection::OBEY_PARENT;
			// Only a row that is no map fails to read; it keeps a new row's values
			const bool isMap = decode(*row, docRow, minY, context).has_value();
			everyRowHasY = everyRowHasY && isMap && row->find("y") != nullptr;
		}
		entry.in_kit = !record.note_rows.empty() && !everyRowHasY;
	}
	entry.in_kit = entry.in_kit || clip.node->find("kitParams") != nullptr;
	if (!entry.in_kit) {
		for (DocNoteRow& row : record.note_rows) {
			row.kit_row.reset(); // only a kit clip's rows play a drum
		}
	}
	if (arrangement_only) {
		record.section = 255; // an arranger-only clip launches from no section
	}
	document.clip_order.push_back(entry);
}

/// Points each session macro the file named by place (@p legacy) at its clip or output; a launch or a cycle that names
/// none is no macro.
void resolve_session_macros(const LegacyMacroTargets& legacy, SongDocument& document) {
	std::vector<uint32_t> sessionIds;
	for (const SongDocument::ClipEntry& entry : document.clip_order) {
		if (!entry.arrangement_only) {
			sessionIds.push_back(entry.id);
		}
	}
	for (size_t slot = 0; slot < document.arrangement.session_macros.size(); slot++) {
		SessionMacro& m = document.arrangement.session_macros[slot];
		if (auto index = legacy.clip_index[slot]; index && *index >= 0 && *index < std::ssize(sessionIds)) {
			m.clip_id = sessionIds[*index];
		}
		if (auto index = legacy.output_index[slot];
		    index && *index >= 0 && *index < std::ssize(document.output_order)) {
			m.output_id = document.output_order[*index].id;
		}
		if ((m.kind == SessionMacroKind::CLIP_LAUNCH && !m.clip_id)
		    || (m.kind == SessionMacroKind::OUTPUT_CYCLE && !m.output_id)) {
			m.kind = SessionMacroKind::NO_MACRO;
		}
	}
}

} // namespace

const SongDocument::ClipEntry* SongDocument::clip_entry(uint32_t id) const {
	auto it = std::ranges::find(clip_order, id, &ClipEntry::id);
	return it != clip_order.end() ? &*it : nullptr;
}

std::expected<SongDocument, LoadError> decode_song(const Value& root, SongSource source, const CodecPlugins& plugins) {
	if (!root.isMap()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	const Value* song = root.find("song");
	if (song == nullptr || !song->isMap()) {
		return std::unexpected(LoadError::MISSING_SONG);
	}
	SongDocument document;
	const DecodeContext context = decode_context(*song);
	(void)decode(*song, document.transport);
	(void)decode(*song, document.groove, context);
	if (auto read = decode(*song, source, music::built_in_scales(), document.scale); !read) {
		return std::unexpected(read.error());
	}
	if (auto mode = int_of(song->find("activeModFunction"))) {
		document.mod_knob_mode = static_cast<uint8_t>(*mode); // a byte, as the firmware reads it
	}
	if (const Value* reverb = song->find("reverb")) {
		(void)decode(*reverb, document.reverb, context);
	}
	LegacyMacroTargets legacy;
	(void)decode(*song, document.arrangement, document.mappings, &legacy);
	decode_mappings(*song, ControlsAddress{ControlsAddress::Kind::SONG, 0}, document.mappings,
	                naming_of("song", plugins));
	const int32_t magnitude = document.transport.input_tick_magnitude();
	if (plugins.chains.decode != nullptr) {
		document.master_effects = plugins.chains.decode(*song, ChainHome::MASTER, magnitude);
	}

	const auto sessionClips = clip_list(*song, {"sessionClips", "tracks"});
	const auto arrangementClips = clip_list(*song, {"arrangementOnlyTracks", "arrangementOnlyClips"});
	const Value* instruments = song->find("instruments");
	const auto outputs = instruments != nullptr ? children(*instruments) : std::vector<NamedChild>{};

	SongIds ids;
	see_ids({&sessionClips, &arrangementClips}, outputs, ids);
	decode_outputs(outputs, ids, magnitude, context.firmware, plugins, document);
	for (const auto* list : {&sessionClips, &arrangementClips}) {
		for (const NamedChild& clip : *list) {
			if (is_clip_element(clip.name) && clip.node->isMap()) {
				decode_clip(clip, list == &arrangementClips, ids.clips, context, document);
			}
		}
	}
	resolve_session_macros(legacy, document);
	return document;
}

Value encode_song(const SongDocument& song, std::string_view firmware_version, const CodecPlugins& plugins) {
	auto map = Value::makeMap();
	map.set("firmwareVersion", Value::makeScalar(std::string(firmware_version)));
	const int32_t magnitude = song.transport.input_tick_magnitude();
	append_entries(map, encode(song.transport));
	append_entries(map, encode(song.groove, magnitude));
	append_entries(map, encode(song.scale, music::built_in_scales()));
	map.set("activeModFunction", Value::makeNumber(song.mod_knob_mode));
	map.set("reverb", encode(song.reverb, magnitude));
	map.set("sections", encode_sections(song.arrangement, song.mappings));
	encode_mappings(song.mappings, ControlsAddress{ControlsAddress::Kind::SONG, 0}, map, naming_of("song", plugins));
	if (plugins.chains.encode != nullptr) {
		plugins.chains.encode(song.master_effects, map, magnitude);
	}
	if (Value macros = encode_macros(song.arrangement); !macros.items().empty()) {
		map.set("sessionMacros", std::move(macros));
	}

	auto instruments = Value::makeArray();
	for (const SongDocument::OutputEntry& entry : song.output_order) {
		auto element = Value::makeMap();
		element.set("id", Value::makeNumber(entry.id));
		const DocOutput& output = song.outputs.at(entry.id);
		append_entries(element, encode_identity(output, entry.element));
		if (entry.element == "audioTrack") {
			int64_t index = 0; // the engine writes the first output's place when there is no source
			for (size_t i = 0; i < song.output_order.size(); i++) {
				if (output.audio->recording_from_output_id == song.output_order[i].id) {
					index = static_cast<int64_t>(i);
				}
			}
			element.set("outputRecordingIndex", Value::makeNumber(index));
		}
		if (const deluge::plugin::ParamNaming* naming = naming_of(entry.element, plugins)) {
			encode_controls(output.controls.value(), *naming, element);
			encode_mappings(song.mappings, ControlsAddress{ControlsAddress::Kind::OUTPUT, entry.id}, element, naming);
		}
		if (has_input(entry.element)) {
			encode_mappings(song.mappings, TrackOwner{entry.id, entry.element == "kit"}, element);
		}
		if (output.effects && plugins.chains.encode != nullptr) {
			plugins.chains.encode(*output.effects, element, magnitude);
		}
		if (output.instrument && plugins.instruments.encode != nullptr) {
			plugins.instruments.encode(output.instrument->state, element, magnitude);
			append_entries(element, encode_routing(output.instrument->routing));
		}
		if (output.arp) {
			// A sound's element holds the arp's sync level relative to the song's tick magnitude.
			element.set("arpeggiator", encode(*output.arp, magnitude));
		}
		if (!entry.drums.empty()) {
			auto sources = Value::makeArray();
			for (const SongDocument::DrumEntry& drum : entry.drums) {
				auto drumElement = Value::makeMap();
				drumElement.set("id", Value::makeNumber(drum.id));
				const DocDrum& drumRecord = song.drums.at(drum.id);
				append_entries(drumElement, encode_identity(drumRecord));
				if (drumRecord.drum_type == DrumType::SOUND) {
					if (const deluge::plugin::ParamNaming* naming = naming_of("sound", plugins)) {
						encode_controls(drumRecord.controls, *naming, drumElement);
						encode_mappings(song.mappings, ControlsAddress{ControlsAddress::Kind::DRUM, drum.id},
						                drumElement, naming);
					}
				}
				encode_mappings(song.mappings, DrumOwner{drum.id}, drumElement);
				if (drumRecord.arp && drumRecord.drum_type != DrumType::SOUND) {
					drumElement.set("arpeggiator", encode(*drumRecord.arp, std::nullopt));
				}
				if (drumRecord.instrument && plugins.instruments.encode != nullptr) {
					plugins.instruments.encode(drumRecord.instrument->state, drumElement, magnitude);
					append_entries(drumElement, encode_routing(drumRecord.instrument->routing));
				}
				if (drumRecord.arp && drumRecord.drum_type == DrumType::SOUND) {
					// A sound's element holds the arp's sync level relative to the song's tick magnitude.
					drumElement.set("arpeggiator", encode(*drumRecord.arp, magnitude));
				}
				sources.append(boxed(drum.element, std::move(drumElement)));
			}
			element.set("soundSources", std::move(sources));
			if (output.selected_drum) {
				const auto at = std::ranges::find(entry.drums, *output.selected_drum, &SongDocument::DrumEntry::id);
				if (at != entry.drums.end()) {
					element.set("selectedDrumIndex", Value::makeNumber(at - entry.drums.begin()));
				}
			}
		}
		instruments.append(boxed(entry.element, std::move(element)));
	}
	map.set("instruments", std::move(instruments));

	auto sessionClips = Value::makeArray();
	auto arrangementClips = Value::makeArray();
	for (const SongDocument::ClipEntry& entry : song.clip_order) {
		const DocClip& record = song.clips.at(entry.id);
		auto element = Value::makeMap();
		element.set("id", Value::makeNumber(entry.id));
		append_entries(element, encode(record));
		encode_mappings(song.mappings, ClipOwner{entry.id}, element);
		if (song.transport.sync_scaling_clip_id == entry.id) {
			element.set("isSyncScaleClip", Value::makeNumber(1));
		}
		if (entry.audio) {
			append_entries(element, encode(song.audio_clips.at(entry.id)));
		}
		if (!record.note_rows.empty()) {
			auto rows = Value::makeArray();
			for (const DocNoteRow& row : record.note_rows) {
				rows.append(boxed("noteRow", encode(row, entry.in_kit)));
			}
			element.set("noteRows", std::move(rows));
		}
		(entry.arrangement_only ? arrangementClips : sessionClips)
		    .append(boxed(entry.audio ? "audioClip" : "instrumentClip", std::move(element)));
	}
	map.set("sessionClips", std::move(sessionClips));
	map.set("arrangementOnlyTracks", std::move(arrangementClips));

	auto root = Value::makeMap();
	root.set("song", std::move(map));
	return root;
}

std::expected<PresetDocument, LoadError> decode_preset(const Value& root, const CodecPlugins& plugins,
                                                       int32_t tick_magnitude) {
	if (!root.isMap()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	// A synth preset's element is `sound`; files before it was renamed call it `synth`.
	constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kRoots{
	    {{"sound", "sound"}, {"synth", "sound"}, {"kit", "kit"}, {"midi", "midi"}}};
	for (const auto& [key, element] : kRoots) {
		const Value* node = root.find(key);
		if (node == nullptr || !node->isMap()) {
			continue;
		}
		PresetDocument document;
		IdMinter outputIds;
		IdMinter drumIds;
		see_output(*node, outputIds, drumIds);
		// A preset's root names the firmware that wrote it; one that names none is read as the oldest. A preset has no
		// other output to record from, so a recording index has nothing to name.
		(void)decode_output(NamedChild{.name = element, .node = node}, document, outputIds, drumIds, tick_magnitude,
		                    serialization::firmware_of(*node, FirmwareVersion::official({})), plugins);
		return document;
	}
	return std::unexpected(LoadError::MISSING_PRESET);
}

} // namespace deluge::project
