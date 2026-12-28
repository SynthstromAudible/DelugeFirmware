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
/// @brief The MIDI settings as clean documents: a device's settings (kind `midiDevice`), a mappings file
///        (`midiMappings`) and MIDI follow's settings (`midiFollow`), each under the shared `deluge` header.

#include "project/midi_settings.h"
#include "serialization/schema/report.h"
import deluge.serialization.value;

import std;

namespace deluge::project {

/// @brief A device's settings as a clean document.
/// @param settings The settings.
/// @param firmware The firmware writing it.
/// @return The document.
[[nodiscard]] serialization::Value encode_midi_device(const MidiDeviceSettings& settings, std::string_view firmware);
/// @brief A device's settings from a clean document.
/// @param root The document.
/// @return The settings and their report; or why the document could not be read.
[[nodiscard]] std::expected<serialization::schema::Loaded<MidiDeviceSettings>, serialization::schema::LoadError>
decode_midi_device(const serialization::Value& root);

/// @brief A mappings file as a clean document.
/// @param mappings The mappings.
/// @param firmware The firmware writing it.
/// @return The document.
[[nodiscard]] serialization::Value encode_midi_mappings(const MidiMappings& mappings, std::string_view firmware);
/// @brief A mappings file from a clean document.
/// @param root The document.
/// @return The mappings and their report; or why the document could not be read.
[[nodiscard]] std::expected<serialization::schema::Loaded<MidiMappings>, serialization::schema::LoadError>
decode_midi_mappings(const serialization::Value& root);

/// @brief MIDI follow's settings as a clean document.
/// @param follow The settings.
/// @param firmware The firmware writing it.
/// @return The document.
[[nodiscard]] serialization::Value encode_midi_follow(const MidiFollowSettings& follow, std::string_view firmware);
/// @brief MIDI follow's settings from a clean document.
/// @param root The document.
/// @return The settings and their report; or why the document could not be read.
[[nodiscard]] std::expected<serialization::schema::Loaded<MidiFollowSettings>, serialization::schema::LoadError>
decode_midi_follow(const serialization::Value& root);

/// @brief A device's settings as a clean document's JSON text, written through a JsonWriter.
[[nodiscard]] std::string encode_midi_device_json(const MidiDeviceSettings& settings, std::string_view firmware);

/// @brief A device's settings from a clean document's JSON text, read through a JsonReader.
/// @return The settings and their report; or why the text could not be read (Malformed where it is not JSON).
[[nodiscard]] std::expected<serialization::schema::Loaded<MidiDeviceSettings>, serialization::schema::LoadError>
decode_midi_device_json(std::string_view text);

/// @brief A mappings file as a clean document's JSON text.
[[nodiscard]] std::string encode_midi_mappings_json(const MidiMappings& mappings, std::string_view firmware);

/// @brief A mappings file from a clean document's JSON text.
[[nodiscard]] std::expected<serialization::schema::Loaded<MidiMappings>, serialization::schema::LoadError>
decode_midi_mappings_json(std::string_view text);

/// @brief MIDI follow's settings as a clean document's JSON text.
[[nodiscard]] std::string encode_midi_follow_json(const MidiFollowSettings& follow, std::string_view firmware);

/// @brief MIDI follow's settings from a clean document's JSON text.
[[nodiscard]] std::expected<serialization::schema::Loaded<MidiFollowSettings>, serialization::schema::LoadError>
decode_midi_follow_json(std::string_view text);

} // namespace deluge::project
