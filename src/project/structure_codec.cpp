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

#include "project/structure_codec.h"
#include "plugin/types/interpolation_mode.h"
#include "plugin/types/voice_priority.h"
#include "project/codec.h"
#include "project/cv_mode.h"
#include "project/doc_audio_clip.h"
#include "project/doc_clip.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/drum_type.h"
#include "project/main_keys.h"
#include "project/model_memory.h"

#include "project/midi_channels.h"
#include "project/note_codec.h"

#include "plugin/types/setting.h"
#include "project/arp_codec.h"
#include "project/audio_input.h"

#include "project/arrangement.h"
#include "project/launch_style.h"
#include "project/midi_command.h"
#include "project/parts.h"
#include "project/schema/values_schema.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
#include "serialization/tree.h"

import std.compat;

import deluge.base.text.number_format;
import deluge.serialization.value;

namespace deluge::project {

using serialization::int_of;
using serialization::text_of;
using serialization::Value;

namespace {

Value text(std::string_view s) {
	return Value::make_text(std::string(s));
}

/// @brief A mod knob's CC as its `cc` word names it: `none`, `bend`, `aftertouch` (any case, as the firmware reads
/// them) or a number (CC 1 as the Y axis); anything else sends nothing.
ModKnobCc mod_knob_cc_of(const Value* word) {
	if (const std::string* name = text_of(word)) {
		std::string lower = *name;
		std::ranges::transform(lower, lower.begin(),
		                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (lower == "bend") {
			return {.kind = ModKnobCc::Kind::BEND};
		}
		if (lower == "aftertouch") {
			return {.kind = ModKnobCc::Kind::AFTERTOUCH};
		}
		if (lower == "none") {
			return {};
		}
	}
	if (auto number = int_of(word)) {
		// CC 1, the mod wheel, is read as the Y axis, as the firmware reads it.
		return {.kind = ModKnobCc::Kind::NUMBER,
		        .number = *number == 1 ? ModKnobCc::kYAxisNumber : static_cast<uint8_t>(*number)};
	}
	return {};
}

/// @brief A MIDI track's `modKnobs`, each knob's `cc` word in turn.
Value encode_mod_knob_ccs(const PartArray<ModKnobCc>& ccs) {
	Value knobs = Value::make_array();
	for (const ModKnobCc& cc : ccs) {
		Value knob = Value::make_map();
		switch (cc.kind) {
		case ModKnobCc::Kind::NUMBER:
			knob.set("cc", Value::make_integer(cc.number));
			break;
		case ModKnobCc::Kind::BEND:
			knob.set("cc", text("bend"));
			break;
		case ModKnobCc::Kind::AFTERTOUCH:
			knob.set("cc", text("aftertouch"));
			break;
		case ModKnobCc::Kind::NONE:
			knob.set("cc", text("none"));
			break;
		}
		Value box = Value::make_map();
		box.set("modKnob", std::move(knob));
		knobs.append(std::move(box));
	}
	return knobs;
}

bool is_midi_element(std::string_view element) {
	return element == "midi" || element == "midiChannel" || element == "mpeZone";
}

} // namespace

Value encode(const DocClip& clip) {
	auto map = Value::make_map();
	if (!clip.fields.name.empty()) {
		map.set("clipName", text(clip.fields.name));
	}
	if (clip.fields.sequence_direction != SequenceDirection::FORWARD) {
		map.set("sequenceDirection", text(to_string(clip.fields.sequence_direction)));
	}
	for (std::string_view path : {"midiBank", "midiSub", "midiPGM", "bendRange", "bendRangeMPE"}) {
		if (const std::optional<int32_t>* value = value_at(clip.fields.values, path); value->has_value()) {
			map.set(std::string{path}, Value::make_integer(**value));
		}
	}
	if (clip.fields.values.arp) {
		map.set("arpeggiator", encode(*clip.fields.values.arp, std::nullopt));
	}
	map.set("length", Value::make_integer(clip.fields.loop_length));
	map.set("colourOffset", Value::make_integer(clip.fields.colour_offset));
	if (clip.fields.section != 255) {
		map.set("section", Value::make_integer(clip.fields.section));
	}
	if (clip.fields.launch_style != LaunchStyle::DEFAULT) {
		map.set("launchStyle", text(to_string(clip.fields.launch_style)));
	}
	return map;
}

std::expected<void, LoadError> decode(const Value& clipElement, DocClip& clip) {
	if (!clipElement.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	if (auto section = int_of(clipElement.find("section"))) {
		clip.fields.section = std::min(static_cast<uint8_t>(*section), static_cast<uint8_t>(kMaxNumSections - 1));
	}
	if (auto colour = int_of(clipElement.find("colourOffset"))) {
		clip.fields.colour_offset = static_cast<int16_t>(*colour);
	}
	if (const std::string* name = text_of(clipElement.find("clipName"))) {
		clip.fields.name = *name;
	}
	if (const std::string* direction = text_of(clipElement.find("sequenceDirection"))) {
		clip.fields.sequence_direction = parse_sequence_direction(*direction).value_or(SequenceDirection::FORWARD);
	}
	for (std::string_view path : {"midiBank", "midiSub", "midiPGM", "bendRange", "bendRangeMPE"}) {
		if (auto value = int_of(clipElement.find(path))) {
			*value_at(clip.fields.values, path) = *value;
		}
	}
	if (const Value* arp = clipElement.find("arpeggiator")) {
		decode(*arp, clip.fields.values.arp.emplace(), std::nullopt);
	}
	if (const std::string* style = text_of(clipElement.find("launchStyle"))) {
		clip.fields.launch_style = parse_launch_style(*style).value_or(LaunchStyle::DEFAULT);
	}
	const Value* length = clipElement.find("length");
	if (length == nullptr) {
		length = clipElement.find("trackLength");
	}
	if (auto value = int_of(length)) {
		clip.fields.loop_length = std::max<int32_t>(1, *value);
	}
	// Main's keys of the clip's own param set (a synth's, a kit's or an audio clip's), as the loader keeps them
	for (std::string_view set : {"soundParams", "kitParams", "params"}) {
		if (const Value* params = clipElement.find(set)) {
			keep_main_keys_at(*params, MainKeyHome::Params, kClipParamsKey, clip.extras);
		}
	}
	return {};
}

Value encode(const DocNoteRow& row, bool in_kit) {
	auto map = Value::make_map();
	if (!in_kit) {
		map.set("y", Value::make_integer(row.y));
	}
	if (row.muted) {
		map.set("muted", Value::make_integer(1));
	}
	if (in_kit) {
		map.set("colourOffset", Value::make_integer(row.colour_offset));
	}
	if (row.loop_length_if_independent != 0) {
		map.set("length", Value::make_integer(row.loop_length_if_independent));
	}
	if (row.sequence_direction != SequenceDirection::OBEY_PARENT) {
		map.set("sequenceDirection", text(to_string(row.sequence_direction)));
	}
	if (row.bend_range) {
		map.set("bendRange", Value::make_integer(*row.bend_range));
	}
	if (in_kit && row.kit_row) {
		map.set("drumId", Value::make_integer(static_cast<int32_t>(std::to_underlying(*row.kit_row))));
	}
	write_main_keys(row.extras, MainKeyHome::NoteRow, map, map);
	return map;
}

std::expected<void, LoadError> decode(const Value& rowElement, DocNoteRow& row, int32_t& min_y,
                                      const DecodeContext& context) {
	if (!rowElement.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	if (auto length = int_of(rowElement.find("length"))) {
		row.loop_length_if_independent = *length;
	}
	if (auto muted = int_of(rowElement.find("muted"))) {
		row.muted = *muted != 0;
	}
	if (auto y = int_of(rowElement.find("y"))) {
		row.y = static_cast<int16_t>(*y);
	}
	if (auto colour = int_of(rowElement.find("colourOffset"))) {
		row.colour_offset = static_cast<int8_t>(*colour);
	}
	if (const std::string* direction = text_of(rowElement.find("sequenceDirection"))) {
		row.sequence_direction = parse_sequence_direction(*direction).value_or(SequenceDirection::FORWARD);
	}
	if (auto bend = int_of(rowElement.find("bendRange"))) {
		row.bend_range = *bend;
	}
	if (auto drum = int_of(rowElement.find("drumId"))) {
		row.kit_row = KitRowId{static_cast<uint32_t>(*drum)};
	}
	row.y = static_cast<int16_t>(std::max<int32_t>(row.y, static_cast<int16_t>(min_y)));
	min_y = row.y + 1;
	if (!row.notes.assign(decode_notes(rowElement, context.firmware))) {
		model_out_of_memory();
	}
	keep_main_keys(rowElement, MainKeyHome::NoteRow, row.extras);
	return {};
}

Value encode(const DocAudioClip& clip) {
	auto map = Value::make_map();
	map.set("filePath", text(clip.file_path));
	map.set("startSamplePos", Value::make_integer(static_cast<int32_t>(clip.start_pos)));
	map.set("endSamplePos", Value::make_integer(static_cast<int32_t>(clip.end_pos)));
	map.set("pitchSpeedIndependent", Value::make_integer(clip.pitch_and_speed_independent ? 1 : 0));
	if (clip.interpolation_mode == plugin::InterpolationMode::Linear) {
		map.set("linearInterpolation", Value::make_integer(1));
	}
	if (clip.reversed) {
		map.set("reversed", Value::make_integer(1));
	}
	map.set("attack", Value::make_integer(clip.attack));
	map.set("priority", Value::make_integer(static_cast<int32_t>(clip.voice_priority)));
	if (clip.transpose != 0) {
		map.set("transpose", Value::make_integer(clip.transpose));
	}
	if (clip.cents != 0) {
		map.set("cents", Value::make_integer(clip.cents));
	}
	map.set("overdubsShouldCloneAudioTrack", Value::make_integer(clip.overdubs_should_clone ? 1 : 0));
	return map;
}

std::expected<void, LoadError> decode(const Value& clipElement, DocAudioClip& clip) {
	if (!clipElement.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	if (const std::string* path = text_of(clipElement.find("filePath"))) {
		clip.file_path = *path;
	}
	if (auto v = int_of(clipElement.find("overdubsShouldCloneAudioTrack"))) {
		clip.overdubs_should_clone = *v != 0;
	}
	if (auto v = int_of(clipElement.find("startSamplePos"))) {
		clip.start_pos = static_cast<uint64_t>(static_cast<int64_t>(*v));
	}
	if (auto v = int_of(clipElement.find("endSamplePos"))) {
		clip.end_pos = static_cast<uint64_t>(static_cast<int64_t>(*v));
	}
	if (auto v = int_of(clipElement.find("pitchSpeedIndependent"))) {
		clip.pitch_and_speed_independent = *v != 0;
	}
	if (auto v = int_of(clipElement.find("linearInterpolation")); v && *v != 0) {
		clip.interpolation_mode = plugin::InterpolationMode::Linear;
	}
	if (auto v = int_of(clipElement.find("attack"))) {
		clip.attack = *v;
	}
	if (auto v = int_of(clipElement.find("priority"))) {
		clip.voice_priority = plugin::voice_priority_from(*v);
	}
	if (auto v = int_of(clipElement.find("reversed"))) {
		clip.reversed = *v != 0;
	}
	if (auto v = int_of(clipElement.find("transpose"))) {
		clip.transpose = static_cast<int16_t>(*v);
	}
	if (auto v = int_of(clipElement.find("cents"))) {
		clip.cents = static_cast<int8_t>(*v);
	}
	return {};
}

DocOutput new_output(std::string_view element) {
	DocOutput output;
	// The mod knobs a new output's gold knobs start on: the second set (1), but a MIDI output's first (0). A file
	// without `activeModFunction` (every preset) leaves it here.
	output.mod_knob_mode = 1;
	if (is_midi_element(element)) {
		output.device.write().output_mpe_y = kMidiOutputMpeYDefault;
		output.mod_knob_mode = 0;
	}
	return output;
}

Value encode_identity(const DocOutput& output, std::string_view element) {
	auto map = Value::make_map();
	if (output.arrangement->muted_in_arrangement) {
		map.set("isMutedInArrangement", Value::make_integer(1));
	}
	if (output.arrangement->soloing_in_arrangement) {
		map.set("isSoloingInArrangement", Value::make_integer(1));
	}
	map.set("isArmedForRecording", Value::make_integer(output.arrangement->armed_for_recording ? 1 : 0));
	map.set("activeModFunction", Value::make_integer(output.mod_knob_mode));
	map.set("colour", Value::make_integer(output.identity->colour));
	if (element == "audioTrack") {
		map.set("name", text(output.identity->name));
		map.set("mode", text(kAudioModeWords[output.audio->audio_mode]));
		map.set("inputChannel", text(kInputChannelWords[output.audio->input_channel]));
		return map;
	}
	if (!output.identity->name.empty()) {
		map.set("presetName", text(output.identity->name));
	}
	if (!output.identity->dir_path.empty()) {
		map.set("presetFolder", text(output.identity->dir_path));
	}
	map.set("defaultVelocity", Value::make_integer(output.identity->default_velocity));
	if (is_midi_element(element)) {
		if (output.device->channel == kMidiChannelLowerZone || output.device->channel == kMidiChannelUpperZone) {
			map.set("zone", text(output.device->channel == kMidiChannelLowerZone ? "lower" : "upper"));
		}
		else if (output.device->channel == kMidiChannelTranspose) {
			map.set("internalDest", text("transpose"));
		}
		else {
			map.set("channel", Value::make_integer(output.device->channel));
		}
		map.set("suffix", Value::make_integer(output.device->channel_suffix));
		auto polyToMono = Value::make_map();
		polyToMono.set("aftertouch", Value::make_integer(output.device->collapse_aftertouch ? 1 : 0));
		polyToMono.set("mpe", Value::make_integer(output.device->collapse_mpe ? 1 : 0));
		polyToMono.set("yCC", Value::make_integer(output.device->output_mpe_y));
		map.set("polyToMonoConversion", std::move(polyToMono));
		if (!output.mod_knob_ccs.empty()) {
			map.set("modKnobs", encode_mod_knob_ccs(output.mod_knob_ccs));
		}
		auto definition = Value::make_map();
		definition.set("name", text(output.device->device_definition_file_name));
		auto device = Value::make_map();
		device.set("definitionFile", std::move(definition));
		auto labels = Value::make_map();
		for (const auto& [cc, label] : output.device->cc_labels) {
			labels.set(deluge::base::text::int_text(cc), text(label));
		}
		device.set("ccLabels", std::move(labels));
		auto hide = Value::make_map();
		hide.set("value", Value::make_integer(output.device->hide_unlabeled_cc ? 1 : 0));
		device.set("hideUnlabeledCC", std::move(hide));
		map.set("midiDevice", std::move(device));
	}
	else if (element == "cvChannel") {
		map.set("channel", Value::make_integer(output.device->channel));
		map.set("cv2Source", Value::make_integer(static_cast<int32_t>(output.device->cv2_source)));
	}
	// A clipless melodic track's ranges, only where one was set: a file with none is as before
	if (element != "kit" && output.bend_range) {
		map.set("bendRange", Value::make_integer(*output.bend_range));
	}
	if (element != "kit" && output.bend_range_mpe) {
		map.set("bendRangeMPE", Value::make_integer(*output.bend_range_mpe));
	}
	return map;
}

std::expected<void, LoadError> decode_identity(const Value& outputElement, std::string_view element,
                                               DocOutput& output) {
	if (!outputElement.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	const Value& o = outputElement;
	if (auto v = int_of(o.find("isMutedInArrangement"))) {
		output.arrangement.write().muted_in_arrangement = *v != 0;
	}
	if (auto v = int_of(o.find("isSoloingInArrangement"))) {
		output.arrangement.write().soloing_in_arrangement = *v != 0;
	}
	if (auto v = int_of(o.find("isArmedForRecording"))) {
		output.arrangement.write().armed_for_recording = *v != 0;
	}
	if (auto v = int_of(o.find("trackLink"))) { // #5425's songs; a preset holds none, and we write songs as JSON
		output.track_link = *v != 0;
	}
	if (auto v = int_of(o.find("activeModFunction"))) {
		output.mod_knob_mode = static_cast<uint8_t>(*v);
	}
	if (auto v = int_of(o.find("colour"))) {
		output.identity.write().colour = static_cast<int16_t>(*v);
	}
	if (element == "audioTrack") {
		if (const std::string* name = text_of(o.find("name"))) {
			output.identity.write().name = *name;
		}
		// A file from before the modes says a monitored track is echoing: today's looper.
		if (auto echoing = int_of(o.find("echoingInput")); echoing && *echoing != 0) {
			output.audio.write().audio_mode = 2;
		}
		if (const std::string* mode = text_of(o.find("mode"))) {
			output.audio.write().audio_mode = static_cast<uint8_t>(index_of_word(kAudioModeWords, *mode).value_or(0));
		}
		if (const std::string* channel = text_of(o.find("inputChannel"))) {
			output.audio.write().input_channel =
			    static_cast<int8_t>(index_of_word(kInputChannelWords, *channel).value_or(0));
		}
		return {};
	}
	if (const std::string* name = text_of(o.find("presetName"))) {
		output.identity.write().name = *name;
	}
	if (const std::string* folder = text_of(o.find("presetFolder"))) {
		output.identity.write().dir_path = *folder;
	}
	if (auto v = int_of(o.find("bendRange"))) {
		output.bend_range = static_cast<int32_t>(*v);
	}
	if (auto v = int_of(o.find("bendRangeMPE"))) {
		output.bend_range_mpe = static_cast<int32_t>(*v);
	}
	if (auto v = int_of(o.find("defaultVelocity"))) {
		const auto velocity = static_cast<uint8_t>(*v);
		if (velocity != 0 && velocity < 128) {
			output.identity.write().default_velocity = velocity;
		}
	}
	if (is_midi_element(element)) {
		if (auto v = int_of(o.find("channel"))) {
			output.device.write().channel = *v;
		}
		if (auto v = int_of(o.find("midiChannel"))) {
			output.device.write().channel = *v;
		}
		if (const std::string* zone = text_of(o.find("zone"))) {
			if (*zone == "lower") {
				output.device.write().channel = kMidiChannelLowerZone;
			}
			else if (*zone == "upper") {
				output.device.write().channel = kMidiChannelUpperZone;
			}
		}
		if (const std::string* dest = text_of(o.find("internalDest")); dest != nullptr && *dest == "transpose") {
			output.device.write().channel = kMidiChannelTranspose;
		}
		if (auto v = int_of(o.find("suffix"))) {
			output.device.write().channel_suffix = *v;
		}
		if (const Value* modKnobs = o.find("modKnobs")) {
			for (const Value* knob : serialization::elements_named(*modKnobs, "modKnob")) {
				output.mod_knob_ccs.push_back(mod_knob_cc_of(knob->is_map() ? knob->find("cc") : nullptr));
			}
		}
		if (const Value* polyToMono = o.find("polyToMonoConversion"); polyToMono != nullptr && polyToMono->is_map()) {
			if (auto v = int_of(polyToMono->find("aftertouch"))) {
				output.device.write().collapse_aftertouch = *v != 0;
			}
			if (auto v = int_of(polyToMono->find("mpe"))) {
				output.device.write().collapse_mpe = *v != 0;
			}
			if (auto v = int_of(polyToMono->find("yCC"))) {
				output.device.write().output_mpe_y = static_cast<uint8_t>(*v);
			}
		}
		if (const Value* device = o.find("midiDevice"); device != nullptr && device->is_map()) {
			if (const Value* definition = device->find("definitionFile");
			    definition != nullptr && definition->is_map()) {
				if (const std::string* name = text_of(definition->find("name"))) {
					output.device.write().device_definition_file_name = *name;
				}
			}
			if (const Value* labels = device->find("ccLabels"); labels != nullptr && labels->is_map()) {
				for (const auto& [cc, label] : labels->entries()) {
					const std::optional<int64_t> number = plugin::whole_number(cc);
					const std::string* name = text_of(&label);
					if (number && *number >= 0 && *number < kNumRealCcNumbers && name != nullptr && !name->empty()) {
						output.device.write().cc_labels[static_cast<uint8_t>(*number)] = *name;
					}
				}
			}
			if (const Value* hide = device->find("hideUnlabeledCC"); hide != nullptr) {
				if (auto v = int_of(hide->is_map() ? hide->find("value") : hide)) {
					output.device.write().hide_unlabeled_cc = *v != 0;
				}
			}
		}
	}
	else if (element == "cvChannel") {
		if (auto v = int_of(o.find("channel"))) {
			output.device.write().channel = *v;
		}
		if (auto v = int_of(o.find("cv2Source"))) {
			output.device.write().cv2_source = static_cast<CVMode>(*v);
		}
	}
	return {};
}

std::string_view drum_element(DrumType type) {
	switch (type) {
	case DrumType::MIDI:
		return "midiOutput";
	case DrumType::GATE:
		return "gateOutput";
	case DrumType::SOUND:
		break;
	}
	return "sound";
}

Value encode_identity(const DocDrum& drum) {
	const DrumIdentity& identity = *drum.identity;
	auto map = Value::make_map();
	map.set("name", text(identity.name));
	if (identity.drum_type == DrumType::SOUND && !identity.path.empty()) {
		map.set("path", text(identity.path));
	}
	if (identity.drum_type != DrumType::SOUND) {
		map.set("channel", Value::make_integer(identity.channel));
	}
	if (identity.drum_type == DrumType::MIDI) {
		map.set("note", Value::make_integer(identity.note));
	}
	return map;
}

std::expected<void, LoadError> decode_identity(const Value& drumElement, std::string_view element, DocDrum& drum) {
	if (!drumElement.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	DrumIdentity& identity = drum.identity.write();
	identity.drum_type = DrumType::SOUND;
	if (element == "midiOutput") {
		identity.drum_type = DrumType::MIDI;
	}
	else if (element == "gateOutput") {
		identity.drum_type = DrumType::GATE;
	}
	if (const std::string* name = text_of(drumElement.find("name"))) {
		identity.name = *name;
	}
	if (identity.drum_type == DrumType::SOUND) {
		if (const std::string* path = text_of(drumElement.find("path"))) {
			identity.path = *path;
		}
	}
	if (identity.drum_type != DrumType::SOUND) {
		if (auto v = int_of(drumElement.find("channel"))) {
			identity.channel = static_cast<uint8_t>(*v);
		}
	}
	if (identity.drum_type == DrumType::MIDI) {
		if (auto v = int_of(drumElement.find("note"))) {
			identity.note = static_cast<uint8_t>(*v);
		}
	}
	return {};
}

} // namespace deluge::project
