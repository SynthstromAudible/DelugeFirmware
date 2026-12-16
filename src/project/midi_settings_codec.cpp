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

#include "project/midi_settings_codec.h"

#include "project/clean_header.h"
#include "project/midi_settings.h"
#include "project/midi_settings_store.h"
#include "project/schema/midi_settings_schema.h"
#include "serialization/schema/codec.h"
#include "serialization/schema/report.h"
#include "serialization/value.h"

#include <algorithm>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::project {
namespace {

namespace sch = serialization::schema;
using serialization::Value;

constexpr std::string_view kDeviceKind = "midiDevice";
constexpr std::string_view kMappingsKind = "midiMappings";
constexpr std::string_view kFollowKind = "midiFollow";

/// @p stack without the entries that name no file: a hand-edited stack would otherwise read and write outside
/// `Mappings/`.
void keep_map_names(std::vector<std::string>& stack) {
	std::erase_if(stack, [](const std::string& name) { return !is_file_name(name); });
}

} // namespace

Value encode_midi_device(const MidiDeviceSettings& settings, std::string_view firmware) {
	return make_clean_document(kDeviceKind, firmware, sch::encode(schema::kMidiDeviceSettingsSchema, settings));
}

std::expected<sch::Loaded<MidiDeviceSettings>, sch::LoadError> decode_midi_device(const Value& root) {
	auto loaded = read_clean_document(root, kDeviceKind, schema::kMidiDeviceSettingsSchema);
	if (loaded.has_value()) {
		keep_map_names(loaded->value.mappings);
	}
	return loaded;
}

Value encode_midi_mappings(const MidiMappings& mappings, std::string_view firmware) {
	return make_clean_document(kMappingsKind, firmware, sch::encode(schema::kMidiMappingsSchema, mappings));
}

std::expected<sch::Loaded<MidiMappings>, sch::LoadError> decode_midi_mappings(const Value& root) {
	return read_clean_document(root, kMappingsKind, schema::kMidiMappingsSchema);
}

Value encode_midi_follow(const MidiFollowSettings& follow, std::string_view firmware) {
	return make_clean_document(kFollowKind, firmware, sch::encode(schema::kMidiFollowSchema, follow));
}

std::expected<sch::Loaded<MidiFollowSettings>, sch::LoadError> decode_midi_follow(const Value& root) {
	auto loaded = read_clean_document(root, kFollowKind, schema::kMidiFollowSchema);
	if (loaded.has_value()) {
		keep_map_names(loaded->value.mappings);
	}
	return loaded;
}

} // namespace deluge::project
