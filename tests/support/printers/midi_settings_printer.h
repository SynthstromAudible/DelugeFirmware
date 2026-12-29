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
/// @brief Prints the MIDI settings documents in a failed CppSpec comparison, as the JSON they are written as.
///
/// See mapping_printer.h for why the operators live in the types' own namespace.

#include "project/midi_resolver.h"
#include "project/midi_settings.h"
#include "project/midi_settings_projection.h"
#include "project/schema/midi_settings_schema.h"
#include "serialization/schema/value_codec.h"
#include "serialization/write_json.h"
#include "support/printers/param_target_printer.h"

#include <optional>
#include <ostream>

namespace deluge::project {

/// @brief Prints a device's settings as their JSON.
/// @param os The stream to print to.
/// @param s The settings.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const MidiDeviceSettings& s) {
	return os << serialization::write_json(serialization::schema::encode(schema::kMidiDeviceSettingsSchema, s));
}

/// @brief Prints a binding as a mappings file holding it alone, as JSON.
/// @param os The stream to print to.
/// @param b The binding.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const MidiBinding& b) {
	MidiMappings alone;
	alone.bindings.push_back(b);
	return os << serialization::write_json(serialization::schema::encode(schema::kMidiMappingsSchema, alone));
}

/// @brief Prints a mappings file as its JSON.
/// @param os The stream to print to.
/// @param m The mappings.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const MidiMappings& m) {
	return os << serialization::write_json(serialization::schema::encode(schema::kMidiMappingsSchema, m));
}

/// @brief Prints MIDI follow's settings as their JSON.
/// @param os The stream to print to.
/// @param f The settings.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const MidiFollowSettings& f) {
	return os << serialization::write_json(serialization::schema::encode(schema::kMidiFollowSchema, f));
}

/// @brief Prints a control as the binding a mappings file would hold for it alone, its target the PLAY command.
/// @param os The stream to print to.
/// @param c The control.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const MidiControl& c) {
	return os << MidiBinding{.control = c, .target = CommandBindingTarget{}, .extras = {}};
}

/// @brief Prints a follow CC binding as `CC <n> -> <param> (sound|song)`.
/// @param os The stream to print to.
/// @param b The binding.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const FollowCc& b) {
	return os << "CC " << int{b.cc} << " -> " << b.param << (b.scope == ParamScope::Sound ? " (sound)" : " (song)");
}

/// @brief Prints a control, or "(none)".
/// @param os The stream to print to.
/// @param c The control, if any.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const std::optional<MidiControl>& c) {
	if (!c) {
		return os << "(none)";
	}
	return os << *c;
}

/// @brief Prints a resolved target: its binding by each device that binds it, then its fallback.
/// @param os The stream to print to.
/// @param r The resolved target.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const ResolvedTarget& r) {
	os << "target " << MidiBinding{.control = std::nullopt, .target = r.target, .extras = {}};
	for (const DeviceControl& d : r.devices) {
		os << "\ndevice " << d.device << ": " << d.control;
	}
	return os << "\nfallback: " << r.fallback;
}

} // namespace deluge::project
