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
/// @brief The app's MIDI settings: the one store, the truth, and the engine fields it is projected into (the global
///        command slots and their flash copy, MIDI follow's tables, channels and settings, each device's connection and
///        zones). Every edit goes to the store and is projected back; the menus' flat settings are copied into the
///        store at the save points.

#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/midi_settings_store.h"
#include "storage/byte_channel.h"

#include <cstdint>

namespace deluge::midi::settings {

/// @brief The store.
[[nodiscard]] project::MidiSettings& store();

/// @brief How many times the store has been projected: a reader holding something built from it rebuilds when this
///        moves.
[[nodiscard]] uint32_t generation();

/// @brief A device's factory settings: what a Deluge that has never seen it holds.
[[nodiscard]] project::MidiDeviceSettings factory_device(const project::MidiDeviceRef& device);

/// @brief Projects the store into the engine fields, and rewrites the flash copy of the command slots when they change.
void apply();

/// @brief Copies the flat settings the menus and MPE configuration messages edit in the engine fields (MIDI follow's
///        channels and settings, each device's connection and zones) into the store.
void capture();

/// @brief A save point: capture(), then write what changed. A save asked for while a load or save runs follows it, and
///        captures then: a load running holds a store that is not yet the card's.
void save();

/// @brief Reads the card's settings, replacing the store; imports the old flash settings once; projects; saves what the
///        import or the old-card notice changed.
/// @param on_done Called once when it ends (outcome Parsed, or Unreadable when the card refused something); may be
///                nullptr.
/// @return Whether it was taken (always): one asked for while a load or save runs follows it, before any save waiting
///         (a reinserted card's files replace the store, so what the save would write is not this card's), and a
///         load running when the card changes ends without projecting what it read.
bool load(storage::bytes::DoneFn on_done);

/// @brief A global command's engine slot was learned or cleared (MIDI learn): the store learns or unlearns it, then
///        projects. Saved at the next save point, as today (leaving MIDI learn, closing the settings menu).
void slot_changed(project::GlobalCommand command);

/// @brief Whether the store holds changes not yet written.
[[nodiscard]] bool unsaved();

/// @brief Reset MIDI Follow: its settings to the defaults, the default stack's param bindings gone; saved.
void reset_follow();

/// @brief Reset MIDI Devices: each device's connection and zones to its factory settings, stacks kept; saved.
void reset_devices();

/// @brief The flash settings reset: every learned command gone; saved.
void unlearn_all_commands();

/// @brief The factory reset: `SETTINGS/MIDI/` emptied, then a fresh `Follow.json` with the import done written.
void factory_reset();

} // namespace deluge::midi::settings
