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
#include "plugin/state_handle.h"
#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/set_layout.h"
#include "project/arp_codec.h"
#include "project/arp_record.h"
#include "project/arrangement.h"
#include "project/arrangement_codec.h"
#include "project/audio_input.h"
#include "project/automation_codec.h"
#include "project/backed_params.h"
#include "project/baseline_names.h"
#include "project/baselines.h"
#include "project/codec.h"
#include "project/containers.h"
#include "project/controller_mapping.h"
#include "project/controls_codec.h"
#include "project/doc_clip.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/drum_type.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/main_keys.h"
#include "project/mapping_codec.h"
#include "project/midi_command.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_codec.h"
#include "project/param_encode.h"
#include "project/param_layers.h"
#include "project/preset_document.h"
#include "project/sequence_direction.h"
#include "project/song_codec.h"
#include "project/sound_routing_codec.h"
#include "project/structure_codec.h"
#include "project/timeline_limits.h"
#include "project/topology/ids.h"
#include "project/transport.h"
#include "project/unrecorded.h"
#include "serialization/tree.h"

import std.compat;
import deluge.base.text.ascii;
import deluge.music.core;
import deluge.base.contract;
import deluge.base.text.number_format;
import deluge.serialization.version;
import deluge.serialization.schema;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

using namespace deluge::site::literals;

namespace deluge::project {

using serialization::children;
using serialization::elements_named;
using serialization::int_of;
using serialization::NamedChild;
using serialization::text_of;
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

/// Whether an output @p element is a MIDI output, whatever the element was called when it was saved.
bool is_midi_output(std::string_view element) {
	return element == "midi" || element == "midiChannel" || element == "mpeZone";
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

/// Copies every entry of the Map @p from to the end of @p to. Where audits run, a key @p to already holds is a
/// violation: two owners would each write it, and a decode keeps both.
void append_entries(Value& to, const Value& from) {
	if constexpr (deluge::contract::kAudit) {
		for (const auto& entry : from.entries()) {
			deluge::contract::check(to.find(entry.first) == nullptr, "E466"_f);
		}
	}
	for (const auto& [key, value] : from.entries()) {
		to.set(key, value);
	}
}

Value boxed(std::string_view name, Value element) {
	auto box = Value::make_map();
	box.set(std::string(name), std::move(element));
	return box;
}

/// Lets the minters see the ids @p output and its drums hold, so the ids they mint pass every one of them.
void see_output(const Value& output, IdMinter& outputIds, IdMinter& drumIds) {
	outputIds.see(output);
	if (const Value* sources = output.find("soundSources")) {
		for (const NamedChild& drum : children(*sources)) {
			if (is_drum_element(drum.name) && drum.node->is_map()) {
				drumIds.see(*drum.node);
			}
		}
	}
}

/// How a file being read holds its params, and what its track elements' baseline tables hold until they are taken.
struct ParamsRead {
	/// How each lane a set's element holds is read.
	enum class LaneForm : uint8_t {
		Values,   ///< a value as the firmware has always saved it: the set's lanes are over baseline 0
		Offsets,  ///< ours from param layers on: each lane an offset from its owner's baseline, the rest 0
		Absolute, ///< #5425's: each lane its clip value, the track elements' tables its owners' baselines in part
	};
	const CodecPlugins* plugins;
	LaneForm form{LaneForm::Values};
	/// Each owner's tables, read from its track element where the file saves layers.
	model_map<OwnerId, DecodedBaselines> tables;
	/// Whether a set's automation could not be held: the file is not read, as the firmware's load fails.
	bool out_of_memory{false};

	/// @brief Note what reading a set's element came to.
	void note(const std::expected<void, AutomationError>& read) {
		out_of_memory = out_of_memory || (!read && read.error() == AutomationError::OutOfMemory);
	}
};

/// The bound a clip's automation is read to: its loop length, or the longest sequence where it has none.
int32_t clip_bound(const DocClip& clip) {
	return clip.fields.loop_length > 0 ? clip.fields.loop_length : kMaxSequenceLength;
}

/// The song's tempo as its load sets it, in hundredths of a BPM: from the transport's tick length, in the float steps
/// the firmware takes.
int32_t loaded_tempo(const Transport& transport) {
	float tick = static_cast<float>(transport.samples_per_timer_tick_big) / 4294967296.0F;
	const int32_t magnitude = transport.inside_world_tick_magnitude;
	if (magnitude > 0) {
		tick *= static_cast<float>(uint32_t{1} << magnitude);
	}
	float bpm = 110250.0F / tick;
	if (magnitude < 0) {
		bpm *= static_cast<float>(uint32_t{1} << -magnitude);
	}
	return static_cast<int32_t>(bpm * 100.0F);
}

/// Set the song's tempo lane in @p master to the tempo the transport plays, as a load does where the lane has no
/// automation (a tempo curve plays as saved).
void set_loaded_tempo(DocParamManager& master, const ParamRead& read, const Transport& transport) {
	if (read.naming == nullptr) {
		return;
	}
	const plugin::ParamInfo* tempo = plugin::find_param(read.naming->params, "tempo");
	DocAutoParam* lane = tempo != nullptr ? master.findEngineParam(tempo->id) : nullptr;
	if (lane != nullptr && lane->nodes().empty()) {
		lane->clip_offset = loaded_tempo(transport);
	}
}

/// Every lane of @p store's param blocks and arp at offset 0 with no automation: a set of a file saving layers names
/// only the lanes that have one.
void clear_lanes(DocParamManager& store) {
	const auto clear = [](std::optional<DocParamSet>& block) {
		if (!block) {
			return;
		}
		for (DocAutoParam& lane : block->params) {
			lane.clip_offset = 0;
			lane.clear_nodes();
		}
	};
	for (std::optional<DocParamSet>& block : store.engine_params) {
		clear(block);
	}
	clear(store.arp);
}

/// The set @p element holds, read as @p read: each lane its start, then what the element names.
DocParamManager read_set(const Value& element, const ParamRead& read, ParamsRead& params) {
	DocParamManager store = new_store(read);
	if (params.form == ParamsRead::LaneForm::Offsets) {
		clear_lanes(store);
	}
	params.note(decode_params(element, read, store));
	return store;
}

/// A sound's set read as @p params reads it, to @p up_to: the instrument's params, its arp, its cables.
ParamRead sound_read(int32_t up_to, const ParamsRead& params) {
	return {.naming = naming_of("sound", *params.plugins),
	        .arp = note_devices::arp::params::Owner::Sound,
	        .up_to = up_to,
	        .plugins = params.plugins};
}

/// The baselines @p element (a track element of kind @p holder) holds, kept for @p owner where the file saves layers.
void read_tables(const Value& element, BaselineHolder holder, const OwnerId& owner, std::string_view naming_element,
                 ParamsRead& params) {
	if (params.form == ParamsRead::LaneForm::Values) {
		return;
	}
	DecodedBaselines tables = decode_baselines(element, holder, naming_of(naming_element, *params.plugins),
	                                           params.plugins->instruments.route_of_key);
	if (tables.any_table) {
		params.tables[owner] = std::move(tables);
	}
}

/// The clipless set an output element of @p element holds (`defaultParams`) and its baselines, kept for its owner
/// @p id. A synth's, kit's and audio track's sets are read to the longest sequence, as a song's are; a MIDI track's
/// tables are its CCs' baselines.
template <typename Document>
void read_output_params(const NamedChild& output, uint32_t id, Document& document, ParamsRead& params) {
	const OwnerId owner = OwnerId::instrument(id);
	const BackedParamKey clipless{.owner = owner, .clip_id = std::nullopt};
	const Value* defaults = output.node->find("defaultParams");
	if (output.name == "sound") {
		if (defaults != nullptr) {
			document.backed_params.put(clipless, read_set(*defaults, sound_read(kMaxSequenceLength, params), params),
			                           kUnrecorded);
		}
		read_tables(*output.node, BaselineHolder::Sound, owner, "sound", params);
	}
	else if (output.name == "kit" || output.name == "audioTrack") {
		const bool kit = output.name == "kit";
		const ParamRead read{.naming = naming_of(output.name, *params.plugins),
		                     .arp = kit ? std::optional{note_devices::arp::params::Owner::Kit} : std::nullopt,
		                     .up_to = kMaxSequenceLength,
		                     .plugins = params.plugins};
		if (defaults != nullptr) {
			document.backed_params.put(clipless, read_set(*defaults, read, params), kUnrecorded);
		}
		else if (!kit && output.node->find("clipInstances") == nullptr
		         && output.node->find("trackInstances") == nullptr) {
			// An audio track with nothing to play plays its effects at their starts
			document.backed_params.put(clipless, new_store(read), kUnrecorded);
		}
		read_tables(*output.node, kit ? BaselineHolder::Kit : BaselineHolder::AudioTrack, owner, output.name, params);
	}
	else if (is_midi_output(output.name)) {
		read_tables(*output.node, BaselineHolder::Midi, owner, output.name, params);
	}
}

/// A sound drum's clipless set (`defaultParams`) and its baselines, kept for the drum @p id.
template <typename Document>
void read_drum_params(const Value& drum, uint32_t id, Document& document, ParamsRead& params) {
	const OwnerId owner = OwnerId::drum(id);
	if (const Value* defaults = drum.find("defaultParams")) {
		document.backed_params.put(BackedParamKey{.owner = owner, .clip_id = std::nullopt},
		                           read_set(*defaults, sound_read(kMaxSequenceLength, params), params), kUnrecorded);
	}
	read_tables(drum, BaselineHolder::Sound, owner, "sound", params);
}

/// The output @p output as the records of @p document: its entry, its record, a kit's drums, and its mappings. Ids
/// come from the minters, which have already seen every element's id.
/// @tparam Document A SongDocument or a PresetDocument: each holds outputs, their order, drums and mappings.
/// @return An audio track's `outputRecordingIndex` when its input is a specific track, which the song resolves to an
///         id once every output is read; nullopt otherwise.
template <typename Document>
std::optional<int64_t> decode_output(const NamedChild& output, Document& document, IdMinter& outputIds,
                                     IdMinter& drumIds, int32_t magnitude,
                                     const serialization::version::FirmwareVersion& firmware, ParamsRead& params) {
	const CodecPlugins& plugins = *params.plugins;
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
		decode_mappings(*output.node, ControlsAddress{.kind = ControlsAddress::Kind::OUTPUT, .id = entry.id},
		                document.mappings, naming);
	}
	if (has_input(output.name)) {
		decode_mappings(*output.node, TrackOwner{entry.id, output.name == "kit"}, document.mappings);
	}
	if (has_chain(output.name) && plugins.chains.decode != nullptr) {
		record.effects.write() = plugins.chains.decode(*output.node, ChainHome::TRACK, magnitude);
	}
	read_output_params(output, entry.id, document, params);
	if (const Value* sources = output.node->find("soundSources")) {
		for (const NamedChild& drum : children(*sources)) {
			if (!is_drum_element(drum.name) || !drum.node->is_map()) {
				continue;
			}
			const uint32_t id = drumIds.id_of(*drum.node);
			DocDrum& drumRecord = document.drums[id];
			(void)decode_identity(*drum.node, drum.name, drumRecord);
			keep_main_keys(*drum.node, MainKeyHome::Drum, drumRecord.extras.write());
			// Every kit row has an arp, a new row's when its element holds none.
			ArpRecord& arp_record =
			    drumRecord.arp.write().emplace(new_arp_record(drumRecord.identity->drum_type, magnitude));
			if (const Value* arp = drum.node->find("arpeggiator")) {
				// A sound's element holds the arp's sync level relative to the song's tick magnitude.
				decode(*arp, arp_record,
				       drumRecord.identity->drum_type == DrumType::SOUND ? std::optional<int32_t>{magnitude}
				                                                         : std::nullopt);
			}
			if (drumRecord.identity->drum_type == DrumType::SOUND) {
				if (plugins.instruments.decode != nullptr) {
					drumRecord.instrument.write() =
					    InstrumentSlot{.plugin = std::string(deluge::plugin::kDelugeInstrument.name),
						               .state = plugins.instruments.decode(*drum.node, magnitude, firmware),
						               .routing = decode_routing(*drum.node),
						               .tick_magnitude = magnitude,
						               .extras = {}};
				}
				if (const deluge::plugin::ParamNaming* naming = naming_of("sound", plugins)) {
					drumRecord.controls.write() = decode_controls(*drum.node, *naming);
					decode_mappings(*drum.node, ControlsAddress{.kind = ControlsAddress::Kind::DRUM, .id = id},
					                document.mappings, naming);
				}
				read_drum_params(*drum.node, id, document, params);
			}
			decode_mappings(*drum.node, DrumOwner{id}, document.mappings);
			entry.drums.push_back(
			    {.id = id, .element = std::string(drum_element(document.drums[id].identity->drum_type))});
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
			if (is_clip_element(clip.name) && clip.node->is_map()) {
				ids.clips.see(*clip.node);
			}
		}
	}
	for (const NamedChild& output : outputs) {
		if (is_output_element(output.name) && output.node->is_map()) {
			see_output(*output.node, ids.outputs, ids.drums);
		}
	}
}

/// Reads the song's outputs into @p document; an audio track that records from another, which the file names by its
/// place, holds the other's id.
void decode_outputs(const std::vector<NamedChild>& outputs, SongIds& ids, int32_t magnitude,
                    const serialization::version::FirmwareVersion& firmware, ParamsRead& params,
                    SongDocument& document) {
	std::vector<std::pair<uint32_t, int64_t>> recordingFrom; ///< an audio track's id, and its source's index
	for (const NamedChild& output : outputs) {
		if (!is_output_element(output.name) || !output.node->is_map()) {
			continue;
		}
		if (auto index = decode_output(output, document, ids.outputs, ids.drums, magnitude, firmware, params)) {
			recordingFrom.emplace_back(document.output_order.back().id, *index);
		}
	}
	for (const auto& [id, index] : recordingFrom) {
		if (index >= 0 && index < std::ssize(document.output_order)) {
			document.outputs.at(id).audio.write().recording_from_output_id = document.output_order[index].id;
		}
	}
}

/// @p slot as a preset slot's digits: at least three, zero-padded.
std::string slot_digits(int64_t slot) {
	std::string digits = deluge::base::text::int_text(slot);
	if (slot >= 0 && digits.size() < 3) {
		digits.insert(0, 3 - digits.size(), '0');
	}
	return digits;
}

/// What a clip element names of the output it plays on, gathered as the engine's clip read gathers it.
struct OutputLink {
	enum class Kind : uint8_t { Synth, Kit, MidiOut, CvOut, Audio };
	Kind kind{Kind::Synth};
	std::string name;                  ///< a synth's or kit's preset name, or an audio track's name
	std::optional<std::string> folder; ///< a synth's or kit's preset folder, when the clip names one
	int32_t channel{0};                ///< a MIDI or CV output's channel
	int32_t channel_suffix{-1};        ///< a MIDI output's channel suffix; -1 for none

	/// @brief Takes in @p key if it names the preset: a slot's digits go before the name read so far, a sub-slot's
	/// letter after it, and a name or folder replaces what was read.
	/// @return Whether @p key was one of the preset's keys.
	bool take_preset_key(const NamedChild& key);
	/// @brief Takes in @p key if it says the output's kind or channel: the last of `midiChannel`, `cvChannel`,
	/// `soundParams` and `kitParams` says the kind.
	void take_kind_key(const NamedChild& key);
};

bool OutputLink::take_preset_key(const NamedChild& key) {
	if (key.name == "instrumentPresetSlot") {
		if (auto slot = int_of(key.node)) {
			name.insert(0, slot_digits(*slot));
		}
	}
	else if (key.name == "instrumentPresetSubSlot") {
		if (auto sub = int_of(key.node); sub && *sub >= 0 && *sub < 26) {
			name.push_back(static_cast<char>('A' + *sub));
		}
	}
	else if (key.name == "instrumentPresetName") {
		if (const std::string* text = text_of(key.node)) {
			name = *text;
		}
	}
	else if (key.name == "instrumentPresetFolder") {
		if (const std::string* text = text_of(key.node)) {
			folder = *text;
		}
	}
	else {
		return false;
	}
	return true;
}

void OutputLink::take_kind_key(const NamedChild& key) {
	if (key.name == "midiChannel" || key.name == "cvChannel") {
		kind = key.name == "midiChannel" ? Kind::MidiOut : Kind::CvOut;
		channel = static_cast<int32_t>(int_of(key.node).value_or(0));
	}
	else if (key.name == "midiChannelSuffix") {
		channel_suffix = static_cast<int32_t>(int_of(key.node).value_or(-1));
	}
	else if (key.name == "soundParams") {
		kind = Kind::Synth;
	}
	else if (key.name == "kitParams") {
		kind = Kind::Kit;
	}
}

/// What @p clip names of its output, its keys read in file order as the engine reads them (a synth when nothing says
/// the kind).
OutputLink link_of(const NamedChild& clip) {
	OutputLink link;
	if (clip.name == "audioClip") {
		link.kind = OutputLink::Kind::Audio;
		if (const std::string* name = text_of(clip.node->find("trackName"))) {
			link.name = *name;
		}
		return link;
	}
	for (const NamedChild& key : children(*clip.node)) {
		if (!link.take_preset_key(key)) {
			link.take_kind_key(key);
		}
	}
	return link;
}

/// The folder a synth's or kit's preset is in when its element names none.
std::string_view default_folder(OutputLink::Kind kind) {
	return kind == OutputLink::Kind::Kit ? "KITS" : "SYNTHS";
}

/// Whether the output @p entry of @p document is the one @p link names, by the engine's rule: a synth or kit by its
/// name and folder (case ignored; a missing folder is its kind's default), a MIDI output by channel and suffix, a CV
/// output by channel (either side's "both" matching any), an audio track by its name (case ignored).
bool links_to(const OutputLink& link, const SongDocument::OutputEntry& entry, const SongDocument& document) {
	const DocOutput& output = document.outputs.at(entry.id);
	switch (link.kind) {
	case OutputLink::Kind::Synth:
	case OutputLink::Kind::Kit: {
		if (entry.element != (link.kind == OutputLink::Kind::Kit ? "kit" : "sound")) {
			return false;
		}
		const std::string_view fallback = default_folder(link.kind);
		const std::string& folder = output.identity->dir_path;
		return base::text::caseless_equal(link.name, output.identity->name)
		       && base::text::caseless_equal(link.folder ? std::string_view{*link.folder} : fallback,
		                                     folder.empty() ? fallback : std::string_view{folder});
	}
	case OutputLink::Kind::MidiOut:
		return is_midi_output(entry.element) && output.device->channel == link.channel
		       && output.device->channel_suffix == link.channel_suffix;
	case OutputLink::Kind::CvOut: {
		constexpr int32_t kBoth = 2; // a CV output or clip on both channels
		const int32_t channel = output.device->channel;
		return entry.element == "cvChannel" && (channel == link.channel || channel == kBoth || link.channel == kBoth);
	}
	case OutputLink::Kind::Audio:
		return entry.element == "audioTrack" && base::text::caseless_equal(link.name, output.identity->name);
	}
	return false;
}

/// The id of the first output of @p document, in song order, that @p clip names; 0 when there is none.
uint32_t track_named_by(const NamedChild& clip, const SongDocument& document) {
	const OutputLink link = link_of(clip);
	const auto found = std::ranges::find_if(
	    document.output_order, [&](const SongDocument::OutputEntry& entry) { return links_to(link, entry, document); });
	return found != document.output_order.end() ? found->id : 0;
}

/// The element of the output @p track names, or empty for none.
std::string_view output_element(const SongDocument& document, uint32_t track) {
	const auto found = std::ranges::find(document.output_order, track, &SongDocument::OutputEntry::id);
	return found != document.output_order.end() ? std::string_view{found->element} : std::string_view{};
}

/// An arp set as a MIDI or CV clip's, or a MIDI or gate kit row's, plays it: each lane at the word @p record holds
/// for it, else at its start for @p owner.
DocParamManager arp_set(note_devices::arp::params::Owner owner, const std::optional<ArpRecord>& record,
                        const ParamsRead& params) {
	DocParamManager store =
	    new_store(ParamRead{.naming = nullptr, .arp = owner, .up_to = 0, .plugins = params.plugins});
	if (!record || !store.arp) {
		return store;
	}
	for (const note_devices::arp::params::Param& row : note_devices::arp::params::kParams) {
		const std::optional<int32_t> field =
		    host_value(*record, std::string{"arpeggiator/"} + std::string{row.setting_name});
		if (DocAutoParam* lane = store.arp->find(row.info.id); field && lane != nullptr) {
			set_base(*lane, kUnownedBaseline, note_devices::arp::params::word_of_field(row.info.id, *field));
		}
	}
	return store;
}

/// A kit clip's rows' sets: each row playing a drum of the kit, the first row to play it, keeps its set under (drum,
/// clip). A sound drum's row holds its `soundParams` and expression, read to the row's own length where it has one
/// above 0, else the clip's bound; a MIDI or gate drum's holds its arp alone, at its drum's arp's words.
void read_row_params(const Value& rows, uint32_t kit, uint32_t clip, const DocClip& record, SongDocument& document,
                     ParamsRead& params) {
	const auto entry = std::ranges::find(document.output_order, kit, &SongDocument::OutputEntry::id);
	if (entry == document.output_order.end()) {
		return;
	}
	std::vector<uint32_t> played;
	auto doc_rows = record.note_rows.begin();
	for (const Value* row : elements_named(rows, "noteRow")) {
		const DocNoteRow* doc_row = doc_rows != record.note_rows.end() ? &*doc_rows++ : nullptr;
		if (doc_row == nullptr || !doc_row->kit_row || !row->is_map()) {
			continue;
		}
		const uint32_t drum = std::to_underlying(*doc_row->kit_row);
		const bool in_kit = std::ranges::contains(entry->drums, drum, &SongDocument::DrumEntry::id);
		const auto found = document.drums.find(drum);
		if (!in_kit || found == document.drums.end() || std::ranges::contains(played, drum)) {
			continue;
		}
		played.push_back(drum);
		if (found->second.identity->drum_type != DrumType::SOUND) {
			document.backed_params.put(
			    BackedParamKey{.owner = OwnerId::drum(drum), .clip_id = clip},
			    arp_set(note_devices::arp::params::Owner::Row, found->second.arp.value(), params), kUnrecorded);
			continue;
		}
		const Value* sound_params = row->find("soundParams");
		if (sound_params == nullptr) {
			continue;
		}
		const int32_t up_to =
		    doc_row->loop_length_if_independent > 0 ? doc_row->loop_length_if_independent : clip_bound(record);
		DocParamManager store = read_set(*sound_params, sound_read(up_to, params), params);
		params.note(decode_expression(*row, up_to, false, store));
		document.backed_params.put(BackedParamKey{.owner = OwnerId::drum(drum), .clip_id = clip}, std::move(store),
		                           kUnrecorded);
	}
}

/// The sets @p clip's element holds, under the keys the live song holds them by: a synth or kit clip's under its
/// track's (instrument, clip), a kit row's under its drum's, an audio or MIDI clip's own by its id.
void read_clip_params(const Value& clip, const SongDocument::ClipEntry& entry, const DocClip& record,
                      const DecodeContext& context, SongDocument& document, ParamsRead& params) {
	const int32_t up_to = clip_bound(record);
	if (entry.audio) {
		if (const Value* own = clip.find("params")) {
			const ParamRead read{.naming = naming_of("audioTrack", *params.plugins),
			                     .arp = std::nullopt,
			                     .up_to = up_to,
			                     .plugins = params.plugins};
			document.clip_params.put(entry.id, read_set(*own, read, params), kUnrecorded);
		}
		return;
	}
	const std::string_view element = output_element(document, entry.track);
	const BackedParamKey key{.owner = OwnerId::instrument(entry.track), .clip_id = entry.id};
	if (element == "sound") {
		if (const Value* own = clip.find("soundParams")) {
			DocParamManager store = read_set(*own, sound_read(up_to, params), params);
			params.note(decode_expression(clip, up_to, true, store));
			document.backed_params.put(key, std::move(store), kUnrecorded);
		}
	}
	else if (element == "kit") {
		if (const Value* own = clip.find("kitParams")) {
			const ParamRead read{.naming = naming_of("kit", *params.plugins),
			                     .arp = note_devices::arp::params::Owner::Kit,
			                     .up_to = up_to,
			                     .plugins = params.plugins};
			document.backed_params.put(key, read_set(*own, read, params), kUnrecorded);
		}
		if (const Value* rows = clip.find("noteRows")) {
			read_row_params(*rows, entry.track, entry.id, record, document, params);
		}
	}
	else if (element == "cvChannel") {
		// A CV clip holds its arp's set alone
		document.clip_params.put(
		    entry.id, arp_set(note_devices::arp::params::Owner::Clip, record.fields.values.arp, params), kUnrecorded);
	}
	else if (is_midi_output(element)) {
		DocParamManager store = arp_set(note_devices::arp::params::Owner::Clip, record.fields.values.arp, params);
		if (const Value* own = clip.find("midiParams")) {
			params.note(decode_midi_params(*own, context.firmware, up_to, record.fields.loop_length, store));
		}
		params.note(decode_expression(clip, up_to, true, store));
		document.clip_params.put(entry.id, std::move(store), kUnrecorded);
	}
}

/// Make the read sets' layers as the firmware's load does: a file saving layers gives each owner its tables (#5425's
/// in part, the rest taken from its first set, each lane read as its clip value then becoming its offset); a file
/// saving none takes every baseline from its owner's first set. The song's baselines are taken from its own set either
/// way, and a clip saved before it played the routes it lacks pins them.
void take_layers(SongDocument& document, ParamsRead& params, bool routes_follow) {
	// A set's cable list names each cable as the instrument's codec does: by its depth where the codec gives no ids
	const InstrumentCodec& codec = params.plugins->instruments;
	const CableDepthOf depth_of =
	    codec.depth_of_cable != nullptr ? codec.depth_of_cable : +[](plugin::ParamId id) { return id; };
	const CableWordOf word_of =
	    codec.cable_of_depth != nullptr ? codec.cable_of_depth : +[](plugin::ParamId id) { return id; };
	if (params.form == ParamsRead::LaneForm::Values) {
		take_baselines(document, {}, depth_of);
		take_song_baselines(document);
		pin_lacking_routes(document, depth_of, word_of);
		return;
	}
	model_map<OwnerId, NamedBaselines> named;
	for (auto& [owner, tables] : params.tables) {
		*document.baselines.by_owner.write(owner, kUnrecorded) = std::move(tables.table);
		named[owner] = std::move(tables.named);
	}
	if (params.form == ParamsRead::LaneForm::Absolute) {
		take_baselines(document, named, depth_of);
	}
	take_song_baselines(document);
	if (!routes_follow) {
		pin_lacking_routes(document, depth_of, word_of);
	}
}

/// How @p song's lanes are saved, as the firmware's load decides: our layers where it names `paramLayers`, #5425's
/// where it is XML naming c1.4.0 or later as its earliest firmware, else values.
ParamsRead::LaneForm lane_form_of(const Value& song, SongSource source) {
	if (song.find("paramLayers") != nullptr) {
		return ParamsRead::LaneForm::Offsets;
	}
	const std::string* earliest = text_of(song.find("earliestCompatibleFirmware"));
	if (source == SongSource::MainXml && earliest != nullptr
	    && serialization::version::FirmwareVersion::parse(*earliest) >= kUpstreamLayersFirmware) {
		return ParamsRead::LaneForm::Absolute;
	}
	return ParamsRead::LaneForm::Values;
}

/// Reads one clip element, a map, into @p document. It is a kit clip when a row has no `y` or it holds kit params.
void decode_clip(const NamedChild& clip, bool arrangement_only, IdMinter& clip_ids, const DecodeContext& context,
                 ParamsRead& params, SongDocument& document) {
	SongDocument::ClipEntry entry{.id = clip_ids.id_of(*clip.node),
	                              .track = track_named_by(clip, document),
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
			const bool is_map = decode(*row, docRow, minY, context).has_value();
			everyRowHasY = everyRowHasY && is_map && row->find("y") != nullptr;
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
		record.fields.section = 255; // an arranger-only clip launches from no section
	}
	read_clip_params(*clip.node, entry, record, context, document, params);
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

/// The set @p song holds under (@p owner, @p clip), or nullptr.
const DocParamManager* backed_set(const SongDocument& song, const OwnerId& owner, std::optional<uint32_t> clip) {
	return song.backed_params.find(owner, clip);
}

/// Which targets a sound's state plays, as encode_set asks: the instrument codec's answer for the state.
struct LiveInState {
	bool (*is_live)(const plugin::StateHandle& state, plugin::ParamId target);
	const plugin::StateHandle* state;

	[[nodiscard]] plugin::LiveTargets targets() const {
		if (is_live == nullptr || state == nullptr) {
			return {};
		}
		return {.is_live =
		            +[](const void* data, plugin::ParamId target) {
			            const auto* live = static_cast<const LiveInState*>(data);
			            return live->is_live(*live->state, target);
		            },
		        .data = this};
	}
};

/// How a set of an element of kind @p element is written; a sound's targets live as @p state says.
SetEncode set_encode(std::string_view element, bool with_nodes, const LiveInState& live, const CodecPlugins& plugins) {
	const bool sound = element == "sound";
	return {.naming = naming_of(element, plugins),
	        .with_nodes = with_nodes,
	        .live = sound ? live.targets() : plugin::LiveTargets{},
	        .instruments = sound ? &plugins.instruments : nullptr};
}

/// A param element holding @p set as @p how writes it, after the main keys @p extras keeps for it under @p at.
Value param_element(const DocParamManager& set, const SetEncode& how,
                    const serialization::schema::Extras* extras = nullptr, std::string_view at = {}) {
	Value element = Value::make_map();
	if (extras != nullptr) {
		write_main_keys_at(*extras, MainKeyHome::Params, at, element, element);
	}
	append_entries(element, encode_set(set, how));
	return element;
}

/// The baseline tags of @p owner, an element of kind @p element, appended to @p into.
void append_baselines(const SongDocument& song, const OwnerId& owner, std::string_view element,
                      const CodecPlugins& plugins, Value& into) {
	const DocBaselines* table = song.baselines.of(owner);
	if (table == nullptr) {
		return;
	}
	BaselineHolder holder = BaselineHolder::Sound;
	if (element == "kit") {
		holder = BaselineHolder::Kit;
	}
	else if (element == "audioTrack") {
		holder = BaselineHolder::AudioTrack;
	}
	else if (is_midi_output(element)) {
		holder = BaselineHolder::Midi;
	}
	else if (element != "sound") {
		return; // a CV track has no baselines
	}
	append_entries(
	    into, encode_baselines(*table, holder, naming_of(element, plugins), plugins.instruments.route_key).members);
}

/// The clipless set (`defaultParams`) and baseline tags of @p owner, an element of kind @p element, appended to
/// @p into. A sound's clipless set is written without its automation, as the firmware writes it; an audio track's at
/// its starts is left out, as a read of none makes it.
void append_owner_params(const SongDocument& song, const OwnerId& owner, std::string_view element,
                         const LiveInState& live, const CodecPlugins& plugins, Value& into) {
	const DocParamManager* set = backed_set(song, owner, std::nullopt);
	const bool starts = set != nullptr && element == "audioTrack"
	                    && *set
	                           == new_store(ParamRead{.naming = naming_of(element, plugins),
	                                                  .arp = std::nullopt,
	                                                  .up_to = kMaxSequenceLength,
	                                                  .plugins = &plugins});
	if (set != nullptr && !starts && (element == "sound" || has_chain(element))) {
		into.set("defaultParams", param_element(*set, set_encode(element, element != "sound", live, plugins)));
	}
	append_baselines(song, owner, element, plugins, into);
}

/// The song's own params (`songParams`): each lane at its value, the song's baselines added back (a load takes them
/// again).
Value song_params(const SongDocument& song, const CodecPlugins& plugins) {
	return param_element(song_param_values(song), set_encode("song", true, {}, plugins));
}

/// The sets @p entry's clip element holds, appended to @p element: a synth's or kit's own set and a kit's rows', an
/// audio clip's, a MIDI clip's CCs, and the expression of a clip that has it.
void append_clip_params(const SongDocument& song, const SongDocument::ClipEntry& entry, const DocClip& record,
                        const CodecPlugins& plugins, Value& element) {
	if (entry.audio) {
		if (const DocParamManager* const own = song.clip_params.find(entry.id)) {
			element.set("params", param_element(*own, set_encode("audioTrack", true, {}, plugins), &record.extras,
			                                    kClipParamsKey));
		}
		return;
	}
	const auto output = song.outputs.find(entry.track);
	const auto place = std::ranges::find(song.output_order, entry.track, &SongDocument::OutputEntry::id);
	if (output == song.outputs.end() || place == song.output_order.end()) {
		return;
	}
	const std::string& kind = place->element;
	const DocParamManager* own = nullptr;
	if (kind == "sound" || kind == "kit") {
		own = backed_set(song, OwnerId::instrument(entry.track), entry.id);
	}
	else {
		own = song.clip_params.find(entry.id);
	}
	if (own == nullptr) {
		return;
	}
	if (kind == "sound") {
		const LiveInState live{.is_live = plugins.instruments.target_is_live,
		                       .state = output->second.instrument ? &output->second.instrument->state : nullptr};
		element.set("soundParams",
		            param_element(*own, set_encode("sound", true, live, plugins), &record.extras, kClipParamsKey));
	}
	else if (kind == "kit") {
		element.replace_or_append(
		    "kitParams", param_element(*own, set_encode("kit", true, {}, plugins), &record.extras, kClipParamsKey));
		return; // a kit clip's expression is its rows'
	}
	else if (is_midi_output(kind)) {
		if (std::optional<Value> ccs = encode_midi_params(own->midi_params, true)) {
			element.set("midiParams", std::move(*ccs));
		}
	}
	if (own->expression) {
		if (std::optional<Value> expression = encode_expression_data(*own->expression, true)) {
			element.set("expressionData", std::move(*expression));
		}
	}
}

/// The `soundParams` and `expressionData` of a kit clip's row, appended to its element @p row: the set of the drum it
/// plays, held by the first of the clip's rows to play it.
void append_row_params(const SongDocument& song, const SongDocument::ClipEntry& entry, const DocNoteRow& record,
                       std::vector<uint32_t>& played, const CodecPlugins& plugins, Value& row) {
	if (!record.kit_row) {
		return;
	}
	const uint32_t drum = std::to_underlying(*record.kit_row);
	const auto found = song.drums.find(drum);
	if (found == song.drums.end() || found->second.identity->drum_type != DrumType::SOUND
	    || std::ranges::contains(played, drum)) {
		return;
	}
	played.push_back(drum);
	const DocParamManager* set = backed_set(song, OwnerId::drum(drum), entry.id);
	if (set == nullptr) {
		return;
	}
	const LiveInState live{.is_live = plugins.instruments.target_is_live,
	                       .state = found->second.instrument ? &found->second.instrument->state : nullptr};
	row.set("soundParams", param_element(*set, set_encode("sound", true, live, plugins)));
	if (set->expression) {
		if (std::optional<Value> expression = encode_expression_data(*set->expression, true)) {
			row.set("expressionData", std::move(*expression));
		}
	}
}

/// Writes what names @p entry's output in its clip @p element, as the engine's clip writer does, so a read finds the
/// same output again: a synth's or kit's preset name and folder (and a kit clip's `kitParams`, which say its kind), a
/// MIDI output's channel and suffix, a CV output's channel, an audio track's name.
void encode_link(const SongDocument& song, const SongDocument::ClipEntry& entry, Value& element) {
	const auto output = song.outputs.find(entry.track);
	const auto place = std::ranges::find(song.output_order, entry.track, &SongDocument::OutputEntry::id);
	if (output == song.outputs.end() || place == song.output_order.end()) {
		return;
	}
	const std::string& kind = place->element;
	if (kind == "audioTrack") {
		element.set("trackName", Value::make_text(output->second.identity->name));
	}
	else if (is_midi_output(kind)) {
		element.set("midiChannel", Value::make_integer(output->second.device->channel));
		if (output->second.device->channel_suffix != -1) {
			element.set("midiChannelSuffix", Value::make_integer(output->second.device->channel_suffix));
		}
	}
	else if (kind == "cvChannel") {
		element.set("cvChannel", Value::make_integer(output->second.device->channel));
	}
	else {
		element.set("instrumentPresetName", Value::make_text(output->second.identity->name));
		if (!output->second.identity->dir_path.empty()) {
			element.set("instrumentPresetFolder", Value::make_text(output->second.identity->dir_path));
		}
		if (kind == "kit") {
			element.set("kitParams", Value::make_map());
		}
	}
}

/// The element of the drum @p drum of a kit, as the song's `soundSources` holds it.
Value encode_drum(const SongDocument& song, const SongDocument::DrumEntry& drum, int32_t magnitude,
                  const CodecPlugins& plugins) {
	auto drum_element = Value::make_map();
	drum_element.set("id", Value::make_integer(drum.id));
	const DocDrum& drum_record = song.drums.at(drum.id);
	append_entries(drum_element, encode_identity(drum_record));
	if (drum_record.identity->drum_type == DrumType::SOUND) {
		if (const deluge::plugin::ParamNaming* naming = naming_of("sound", plugins)) {
			encode_controls(*drum_record.controls, *naming, drum_element);
			encode_mappings(song.mappings, ControlsAddress{.kind = ControlsAddress::Kind::DRUM, .id = drum.id},
			                drum_element, naming);
		}
	}
	encode_mappings(song.mappings, DrumOwner{drum.id}, drum_element);
	if (drum_record.arp && drum_record.identity->drum_type != DrumType::SOUND) {
		drum_element.set("arpeggiator", encode(*drum_record.arp, std::nullopt));
	}
	if (drum_record.instrument && plugins.instruments.encode != nullptr) {
		plugins.instruments.encode(drum_record.instrument->state, drum_element, magnitude);
		append_entries(drum_element, encode_routing(drum_record.instrument->routing));
	}
	if (drum_record.identity->drum_type == DrumType::SOUND) {
		const LiveInState drum_live{.is_live = plugins.instruments.target_is_live,
		                            .state = drum_record.instrument ? &drum_record.instrument->state : nullptr};
		append_owner_params(song, OwnerId::drum(drum.id), "sound", drum_live, plugins, drum_element);
	}
	if (drum_record.arp && drum_record.identity->drum_type == DrumType::SOUND) {
		// A sound's element holds the arp's sync level relative to the song's tick magnitude.
		drum_element.set("arpeggiator", encode(*drum_record.arp, magnitude));
	}
	return drum_element;
}

/// The element of the output @p entry, as the song's `instruments` holds it.
Value encode_output(const SongDocument& song, const SongDocument::OutputEntry& entry, const CodecPlugins& plugins) {
	const int32_t magnitude = song.transport.input_tick_magnitude();
	auto element = Value::make_map();
	element.set("id", Value::make_integer(entry.id));
	const DocOutput& output = song.outputs.at(entry.id);
	append_entries(element, encode_identity(output, entry.element));
	if (entry.element == "audioTrack") {
		int64_t index = 0; // the engine writes the first output's place when there is no source
		for (size_t i = 0; i < song.output_order.size(); i++) {
			if (output.audio->recording_from_output_id == song.output_order[i].id) {
				index = static_cast<int64_t>(i);
			}
		}
		element.set("outputRecordingIndex", Value::make_integer(index));
	}
	if (const deluge::plugin::ParamNaming* naming = naming_of(entry.element, plugins)) {
		encode_controls(output.controls.value(), *naming, element);
		encode_mappings(song.mappings, ControlsAddress{.kind = ControlsAddress::Kind::OUTPUT, .id = entry.id}, element,
		                naming);
	}
	if (has_input(entry.element)) {
		encode_mappings(song.mappings, TrackOwner{.output_id = entry.id, .kit = entry.element == "kit"}, element);
	}
	if (output.effects && plugins.chains.encode != nullptr) {
		plugins.chains.encode(*output.effects, element, magnitude);
	}
	if (output.instrument && plugins.instruments.encode != nullptr) {
		plugins.instruments.encode(output.instrument->state, element, magnitude);
		append_entries(element, encode_routing(output.instrument->routing));
	}
	const LiveInState output_live{.is_live = plugins.instruments.target_is_live,
	                              .state = output.instrument ? &output.instrument->state : nullptr};
	append_owner_params(song, OwnerId::instrument(entry.id), entry.element, output_live, plugins, element);
	if (output.arp) {
		// A sound's element holds the arp's sync level relative to the song's tick magnitude.
		element.set("arpeggiator", encode(*output.arp, magnitude));
	}
	if (!entry.drums.empty()) {
		auto sources = Value::make_array();
		for (const SongDocument::DrumEntry& drum : entry.drums) {
			sources.append(boxed(drum.element, encode_drum(song, drum, magnitude, plugins)));
		}
		element.set("soundSources", std::move(sources));
		if (output.selected_drum) {
			const auto at = std::ranges::find(entry.drums, *output.selected_drum, &SongDocument::DrumEntry::id);
			if (at != entry.drums.end()) {
				element.set("selectedDrumIndex", Value::make_integer(at - entry.drums.begin()));
			}
		}
	}
	return element;
}

/// The element of the clip @p entry, as the song's clip lists hold it.
Value encode_clip(const SongDocument& song, const SongDocument::ClipEntry& entry, const CodecPlugins& plugins) {
	const DocClip& record = song.clips.at(entry.id);
	auto element = Value::make_map();
	element.set("id", Value::make_integer(entry.id));
	append_entries(element, encode(record));
	encode_mappings(song.mappings, ClipOwner{entry.id}, element);
	encode_link(song, entry, element);
	if (song.transport.sync_scaling_clip_id == entry.id) {
		element.set("isSyncScaleClip", Value::make_integer(1));
	}
	if (entry.audio) {
		append_entries(element, encode(song.audio_clips.at(entry.id)));
	}
	append_clip_params(song, entry, record, plugins, element);
	if (!record.note_rows.empty()) {
		auto rows = Value::make_array();
		std::vector<uint32_t> played;
		for (const DocNoteRow& row : record.note_rows) {
			Value row_element = encode(row, entry.in_kit);
			if (entry.in_kit) {
				append_row_params(song, entry, row, played, plugins, row_element);
			}
			rows.append(boxed("noteRow", std::move(row_element)));
		}
		element.set("noteRows", std::move(rows));
	}
	return element;
}

} // namespace

const SongDocument::ClipEntry* SongDocument::clip_entry(uint32_t id) const {
	auto it = std::ranges::find(clip_order, id, &ClipEntry::id);
	return it != clip_order.end() ? &*it : nullptr;
}

std::optional<TrackId> SongDocument::track_of(ClipId clip) const {
	const ClipEntry* entry = clip_entry(static_cast<uint32_t>(clip));
	if (entry == nullptr || entry->track == 0) {
		return std::nullopt;
	}
	return TrackId{entry->track};
}

std::expected<SongDocument, LoadError> decode_song(const Value& root, SongSource source, const CodecPlugins& plugins) {
	if (!root.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	const Value* song = root.find("song");
	if (song == nullptr || !song->is_map()) {
		return std::unexpected(LoadError::MISSING_SONG);
	}
	SongDocument document;
	const LaneWriteScope lane_scope{LaneWrite::Load}; // a file being read: no history holds it
	const DefaultWriteScope record_scope{LaneWrite::Load};
	const DecodeContext context = decode_context(*song);
	ParamsRead params{.plugins = &plugins, .form = lane_form_of(*song, source), .tables = {}};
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
	decode_mappings(*song, ControlsAddress{.kind = ControlsAddress::Kind::SONG, .id = 0}, document.mappings,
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
	decode_outputs(outputs, ids, magnitude, context.firmware, params, document);
	for (const auto* list : {&sessionClips, &arrangementClips}) {
		for (const NamedChild& clip : *list) {
			if (is_clip_element(clip.name) && clip.node->is_map()) {
				decode_clip(clip, list == &arrangementClips, ids.clips, context, params, document);
			}
		}
	}
	const ParamRead song_read{.naming = naming_of("song", plugins),
	                          .arp = std::nullopt,
	                          .up_to = std::numeric_limits<int32_t>::max(),
	                          .plugins = &plugins};
	const Value* song_params = song->find("songParams");
	document.master_params = song_params != nullptr ? read_set(*song_params, song_read, params) : new_store(song_read);
	if (params.form != ParamsRead::LaneForm::Absolute) {
		set_loaded_tempo(document.master_params, song_read, document.transport);
	}
	if (params.out_of_memory) {
		return std::unexpected(LoadError::OutOfMemory);
	}
	take_layers(document, params, lacking_routes_follow(song->find("paramLayers")));
	resolve_session_macros(legacy, document);
	return document;
}

Value encode_song(const SongDocument& song, std::string_view firmware_version, const CodecPlugins& plugins) {
	auto map = Value::make_map();
	map.set("firmwareVersion", Value::make_text(std::string(firmware_version)));
	map.set("paramLayers", Value::make_integer(2)); // each lane an offset from its owner's baseline
	const int32_t magnitude = song.transport.input_tick_magnitude();
	append_entries(map, encode(song.transport));
	append_entries(map, encode(song.groove, magnitude));
	append_entries(map, encode(song.scale, music::built_in_scales()));
	map.set("activeModFunction", Value::make_integer(song.mod_knob_mode));
	map.set("reverb", encode(song.reverb, magnitude));
	map.set("sections", encode_sections(song.arrangement, song.mappings));
	encode_mappings(song.mappings, ControlsAddress{.kind = ControlsAddress::Kind::SONG, .id = 0}, map,
	                naming_of("song", plugins));
	if (plugins.chains.encode != nullptr) {
		plugins.chains.encode(song.master_effects, map, magnitude);
	}
	map.set("songParams", song_params(song, plugins));
	if (Value macros = encode_macros(song.arrangement); !macros.items().empty()) {
		map.set("sessionMacros", std::move(macros));
	}

	auto instruments = Value::make_array();
	for (const SongDocument::OutputEntry& entry : song.output_order) {
		instruments.append(boxed(entry.element, encode_output(song, entry, plugins)));
	}
	map.set("instruments", std::move(instruments));

	auto sessionClips = Value::make_array();
	auto arrangementClips = Value::make_array();
	for (const SongDocument::ClipEntry& entry : song.clip_order) {
		(entry.arrangement_only ? arrangementClips : sessionClips)
		    .append(boxed(entry.audio ? "audioClip" : "instrumentClip", encode_clip(song, entry, plugins)));
	}
	map.set("sessionClips", std::move(sessionClips));
	map.set("arrangementOnlyTracks", std::move(arrangementClips));

	auto root = Value::make_map();
	root.set("song", std::move(map));
	return root;
}

namespace {

/// A MIDI preset's CC values (`presetMidiValues`), as its load gives them to the track's new clip: each real CC's
/// value, a lane at that offset over no baseline, in the preset's clipless set.
void read_preset_cc_values(const Value& midi, PresetDocument& document) {
	const DecodedBaselines values = decode_baselines(midi, BaselineHolder::Midi, nullptr, nullptr);
	if (values.table.ccs.empty() || document.output_order.empty()) {
		return;
	}
	DocParamManager& set =
	    document.backed_params.write(OwnerId::instrument(document.output_order.front().id), std::nullopt, kUnrecorded);
	for (const auto& [cc, value] : values.table.ccs) {
		if (cc < kNumRealCcNumbers) {
			DocMidiParam lane{.cc = cc, .param = {}};
			lane.param.clip_offset = value;
			set.midi_params.push_back(std::move(lane));
		}
	}
}

} // namespace

std::expected<PresetDocument, LoadError> decode_preset(const Value& root, const CodecPlugins& plugins,
                                                       int32_t tick_magnitude) {
	if (!root.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	// A synth preset's element is `sound`; files before it was renamed call it `synth`.
	constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kRoots{
	    {{"sound", "sound"}, {"synth", "sound"}, {"kit", "kit"}, {"midi", "midi"}}};
	for (const auto& [key, element] : kRoots) {
		const Value* node = root.find(key);
		if (node == nullptr || !node->is_map()) {
			continue;
		}
		PresetDocument document;
		IdMinter outputIds;
		IdMinter drumIds;
		see_output(*node, outputIds, drumIds);
		// A preset's root names the firmware that wrote it; one that names none is read as the oldest. A preset has no
		// other output to record from, so a recording index has nothing to name.
		ParamsRead params{.plugins = &plugins, .form = ParamsRead::LaneForm::Values, .tables = {}};
		(void)decode_output(NamedChild{.name = element, .node = node}, document, outputIds, drumIds, tick_magnitude,
		                    serialization::firmware_of(*node, serialization::version::FirmwareVersion::official({})),
		                    params);
		if (params.out_of_memory) {
			return std::unexpected(LoadError::OutOfMemory);
		}
		if (element == "midi") {
			read_preset_cc_values(*node, document);
		}
		return document;
	}
	return std::unexpected(LoadError::MISSING_PRESET);
}

} // namespace deluge::project
