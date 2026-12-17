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
/// @brief The MIDI settings a card's `SETTINGS/MIDI/` holds, as one store, and every edit made to them: learning and
///        unlearning a command, the three resets, a device's and MIDI follow's flat settings. Pure: what is read from
///        and written to the card is the firmware's (io/midi/midi_settings_files.h); what the app plays from is
///        projected from here (project/midi_settings_projection.h).

#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::project {

/// @brief What became of a settings file when the card was read.
enum class FileState : uint8_t {
	Absent,     ///< not on the card: it holds the defaults
	Loaded,     ///< read
	Unreadable, ///< on the card but not readable: it holds the defaults and is not written until it changes
};

/// @brief A device file, `Devices/<label>.json`.
struct DeviceFile {
	std::string label;           ///< the file's name without `.json`; cosmetic, the device inside is the identity
	MidiDeviceSettings settings; ///< the device, its connection, zones and mappings stack
	FileState state{FileState::Absent};
	bool dirty{false}; ///< changed since it was read or written
};

/// @brief A mappings file, `Mappings/<name>.json`.
struct MappingsFile {
	std::string name; ///< the file's name without `.json`, as stacks name it
	MidiMappings mappings;
	FileState state{FileState::Absent};
	bool dirty{false}; ///< changed since it was read or written
};

/// @brief Everything `SETTINGS/MIDI/` holds.
struct MidiSettings {
	std::vector<DeviceFile> devices;   ///< in the order they were read or made
	std::vector<MappingsFile> library; ///< every map a stack names, and any made since
	MidiFollowSettings follow;         ///< `Follow.json`: MIDI follow's settings and the default stack
	FileState follow_state{FileState::Absent};
	bool follow_dirty{false}; ///< `Follow.json` changed since it was read or written
};

/// @brief A device's factory settings: what it holds before anything is set, and after Reset MIDI Devices.
using FactoryDevice = MidiDeviceSettings (*)(const MidiDeviceRef& device);

/// @brief The name a new device file is given: `DIN`, `USB MIDI`, `USB MPE`, `USB SysEx`, or a peripheral's product
///        name with ` port N` when the reference names a port. Characters a FAT name can't hold become `_`; a label
///        @p taken already holds gets ` (2)`, ` (3)`, … .
/// @param device The device.
/// @param taken  The device files already named.
/// @return The label.
[[nodiscard]] std::string device_label(const MidiDeviceRef& device, std::span<const DeviceFile> taken);

/// @brief Whether @p name can name a settings file in its folder: not empty, no folder in it, nothing FAT refuses, and
///        no trailing dot or space (FAT drops them, so the file would be another's). Device labels and the maps the
///        store names are; a stack read from the card keeps only those that are.
[[nodiscard]] bool is_file_name(std::string_view name);

/// @brief @p device's file, made (dirty, labelled by device_label()) when the store has none.
/// @return The file, valid until the next device file is made.
[[nodiscard]] DeviceFile& device_file(MidiSettings& settings, const MidiDeviceRef& device);

/// @brief The map called @p name, made (empty, Absent) when the library has none.
/// @return The map, valid until the next map is made.
[[nodiscard]] MappingsFile& mappings_file(MidiSettings& settings, std::string_view name);

/// @brief Whether a device file holds nothing a file is needed for: its device's factory settings and no stack.
/// @param file    The file.
/// @param factory The device's factory settings.
[[nodiscard]] bool is_default(const DeviceFile& file, FactoryDevice factory);

/// @brief Learns @p command on @p control: every binding of it in every map goes, then it is bound in the top map of
///        the stack in force, which is made when the stack has none (`Learned`, or `Learned <label>`).
/// @param settings        The store.
/// @param command         The command.
/// @param control         The control it is learned on.
/// @param from            The device the control came from; none for none known.
/// @param differentiating Whether input differentiation is on: the stack in force is then @p from's own (its device
///                        file made if it has none), else the default stack.
void learn_command(MidiSettings& settings, GlobalCommand command, MidiControl control,
                   std::optional<MidiDeviceRef> from, bool differentiating);

/// @brief Unlearns @p command: every binding of it in every map goes.
void unlearn_command(MidiSettings& settings, GlobalCommand command);

/// @brief Reset MIDI Follow: MIDI follow's settings back to the defaults, and every param binding gone from the
///        default stack's maps. The commands, the default stack and both flags stay.
void reset_follow(MidiSettings& settings);

/// @brief Reset MIDI Devices: each device's connection and zones back to its factory settings. Its stack, and the
///        commands in it, stay.
void reset_devices(MidiSettings& settings, FactoryDevice factory);

/// @brief The flash settings reset: every command binding gone from every map. Param bindings stay.
void unlearn_all_commands(MidiSettings& settings);

/// @brief A device's connection and zones as the app holds them, its file made when it has none. Marks the file dirty
///        only when they differ from what it held.
void set_device(MidiSettings& settings, const MidiDeviceRef& device, const MidiConnection& connection,
                const MidiZones& zones);

/// @brief MIDI follow's flat settings as the app holds them: everything in @p flat but its stack and the two flags.
///        Marks `Follow.json` dirty only when they differ from what it held.
void set_follow(MidiSettings& settings, const MidiFollowSettings& flat);

} // namespace deluge::project
