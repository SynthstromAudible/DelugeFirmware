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
/// @brief What the app plays from, projected from the MIDI settings store: the resolver's input, the global command
///        slots (the flash cache and the engine's copy), MIDI follow's CC tables; and the one-time import of the old
///        flash settings into the store.

#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_resolver.h"
#include "project/midi_settings.h"
#include "project/midi_settings_store.h"
#include "project/param_address.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace deluge::project {

/// @brief The store as the resolver reads it: copies, so the source outlives edits to the store.
struct ResolverSource {
	std::vector<NamedMappings> library;
	std::vector<std::vector<std::string>> device_stacks; ///< each device file's stack, in file order
	std::vector<MidiDeviceRef> devices;                  ///< the device each stack is, by the same index
	std::vector<std::string> default_stack;

	/// @brief The resolver's input, viewing this source.
	/// @param factory The factory map; none for none.
	[[nodiscard]] ResolveInput input(const MidiMappings* factory) const;
};

/// @brief The resolver's source for @p settings.
[[nodiscard]] ResolverSource resolver_source(const MidiSettings& settings);

/// @brief A global command's one control, as the flash cache and the engine's slots hold it.
struct CommandSlot {
	std::optional<MidiControl> control;  ///< none: unlearned
	std::optional<MidiDeviceRef> device; ///< the device it was learned from; none for any
	bool operator==(const CommandSlot&) const = default;
};

/// @brief Each command's slot: its control in the default stack (over @p factory) when that binds it, else the first
///        device stack in file order that does, with that stack's device.
[[nodiscard]] std::array<CommandSlot, kGlobalCommandCount> command_slots(const MidiSettings& settings,
                                                                         const MidiMappings& factory);

/// @brief One follow-channel CC binding that MIDI follow's tables take.
struct FollowCc {
	uint8_t cc = 0;
	ParamTarget param{};
	ParamScope scope = ParamScope::Sound;
	bool operator==(const FollowCc&) const = default;
};

/// @brief Which param each CC on the follow channel moves, for the sound under focus and for the song.
struct FollowCcs {
	std::array<std::optional<ParamTarget>, 128> sound{};
	std::array<std::optional<ParamTarget>, 128> global{};
	/// The bindings the tables took, in the order they were written: replayed in this order, a CC goes to the last
	/// param written to it and a param on two CCs reports the last of them.
	std::vector<FollowCc> written;
	bool operator==(const FollowCcs&) const = default;
};

/// @brief MIDI follow's CC tables: each param takes every follow-channel CC binding of it in the topmost map of the
///        default stack that names it, else in @p factory (a binding with no control names it and binds nothing).
///        A CC two params name goes to the one written last: the factory's first, then the stack's maps bottom first,
///        each in binding order.
[[nodiscard]] FollowCcs follow_ccs(const MidiSettings& settings, const MidiMappings& factory);

/// @brief A global command slot as the old flash settings hold it (control_of_legacy()'s encoding).
struct LegacySlot {
	uint8_t channel_or_zone{255};
	uint8_t note_or_cc{255};
	std::optional<MidiDeviceRef> device; ///< none for any device
};

/// @brief The control a legacy slot binds @p command to: the slot's control, its number kept (transpose's too, which
///        is not matched); another command's slot with no note, or a code no control has, binds nothing (only
///        transpose takes a whole channel).
/// @param command The command the slot is for.
/// @param channel_or_zone The slot's channel-or-zone (control_of_legacy()'s encoding).
/// @param note_or_cc The slot's note, CC or program; 255 for none.
/// @return The control, or nullopt when the slot binds nothing.
[[nodiscard]] std::optional<MidiControl> command_control_of_legacy(GlobalCommand command, uint8_t channel_or_zone,
                                                                   uint8_t note_or_cc);

/// @brief @p slot in the old encoding (control_of_legacy()'s inverse): what the flash cache and the engine's slots
/// hold.
[[nodiscard]] LegacySlot legacy_slot(const CommandSlot& slot);

/// @brief The one-time import of the old flash settings. Each learned slot (a slot with no note answers nothing
///        unless its command is transpose, which takes a whole channel) is bound in `Commands` (made, and put at
///        the bottom of the default stack, when missing) or, when it names a device, in that device's `Learned
///        <label>` (made, and put at the bottom of its stack); the old follow settings replace @p settings' only when
///        `Follow.json` was absent. `flashImported` is set and `Follow.json` marked to be written.
void import_flash(MidiSettings& settings, std::span<const LegacySlot, kGlobalCommandCount> slots,
                  const std::optional<MidiFollowSettings>& legacy_follow);

} // namespace deluge::project
