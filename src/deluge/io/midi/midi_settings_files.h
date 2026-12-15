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
/// @brief `SETTINGS/MIDI/` on the card: the MIDI settings store read from it and written to it.
///
/// Every operation goes through the byte channel once boot has finished, one at a time, driven by service() from the
/// settings job; before boot (and in the specs, which never finish booting) it runs inline, to its end, inside the
/// begin call. A file is written whole beside itself as `<name>.tmp`, then swapped in (`TempSwap`); a read that finds
/// no file reads the `.tmp` a swap interrupted after its delete left.

#include "project/midi_settings_store.h"

#include <array>
#include <string_view>

namespace deluge::midi::settings {

/// The folder every MIDI settings file is in.
inline constexpr std::string_view kMidiDir = "SETTINGS/MIDI";
/// MIDI follow's settings and the default stack.
inline constexpr std::string_view kFollowPath = "SETTINGS/MIDI/Follow.json";
/// The device files' folder.
inline constexpr std::string_view kDevicesDir = "SETTINGS/MIDI/Devices";
/// The mappings files' folder.
inline constexpr std::string_view kMappingsDir = "SETTINGS/MIDI/Mappings";
/// The files the firmware kept the MIDI settings in before: one present on a card with no `Follow.json` means the
/// card wants deluge-upgrade.
inline constexpr std::array<std::string_view, 3> kLegacyFiles{"SETTINGS/MIDIDevices.XML", "SETTINGS/MIDIFollow.XML",
                                                              "MIDIDevices.XML"};

/// @brief How a load or save ended: whether every operation in it succeeded, and the caller's context.
using Done = void (*)(bool ok, void* ctx);

/// @brief Reads the card's MIDI settings into @p into, replacing what it held.
///
/// `Follow.json`, then each file in `Devices/`, then every map a stack names. A file that is not there loads as the
/// defaults (`FileState::Absent`); a map a stack names that is not there loads empty, with a notice naming it; a file
/// that is there but does not read or decode loads as the defaults (`FileState::Unreadable`) with a notice naming it, a
/// device file not at all. With no `Follow.json` and an old MIDI file on the card, a notice says the card needs
/// deluge-upgrade, once: `legacy_notice_shown` is set and `Follow.json` marked to be written.
/// @param into The store; it must outlive the load.
/// @param done Called once when the load ends; may be nullptr.
/// @param ctx  Passed to @p done.
/// @return Whether the load began: false while another load or save is running.
bool begin_load(project::MidiSettings& into, Done done, void* ctx);

/// @brief Writes each file of @p from marked dirty, clearing the mark (set again on a file that fails). A device file
///        that holds its factory settings and no stack is deleted instead; a file never marked is never written.
/// @param from    The store; it must outlive the save. What is written is what it holds now.
/// @param factory Each device's factory settings.
/// @param done    Called once when the save ends; may be nullptr.
/// @param ctx     Passed to @p done.
/// @return Whether the save began: false while another load or save is running.
bool begin_save(project::MidiSettings& from, project::FactoryDevice factory, Done done, void* ctx);

/// @brief Empties `SETTINGS/MIDI/`: every file in `Devices/` and `Mappings/`, and `Follow.json`, removed.
/// @param done Called once when it ends; may be nullptr.
/// @param ctx  Passed to @p done.
/// @return Whether it began: false while a load or save is running.
bool begin_clear(Done done, void* ctx);

/// @brief Whether a load or save is running.
[[nodiscard]] bool busy();

/// @brief Whether the last save took bindings from the card into the store: a map the store made without reading it
///        (a learn into a map an unreadable stack named) was merged over the card's copy before it was written, so
///        what the store holds changed under its owner, who projects it again.
[[nodiscard]] bool took_from_card();

/// @brief Advances the running load or save as far as the card lets it. Run from the settings job.
void service();

} // namespace deluge::midi::settings
