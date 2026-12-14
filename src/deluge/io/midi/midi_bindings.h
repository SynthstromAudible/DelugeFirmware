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
/// @brief The firmware's resolved MIDI bindings: whether a message fires a global command, and which param each CC
///        MIDI follow follows, as the resolver answers them.
///
/// Stage 2 resolves today's engine fields through the adapter (midi_settings_adapter.h), rebuilding whenever they
/// differ from the copy it last resolved, so any writer of them is seen by the next lookup.

#include "io/midi/midi_settings_adapter.h"
#include "project/device_settings.h"
#include "project/midi_resolver.h"
#include "project/param_address.h"
#include "ui/controls/follow.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace deluge::midi {
class Device;
} // namespace deluge::midi

/// @brief The resolved bindings and the lookups dispatch makes.
class MidiBindings {
public:
	/// @brief Bindings that answer no command and follow no CC until the first refresh().
	MidiBindings();

	/// @brief Whether a message from @p from fires @p command.
	/// @param command The command.
	/// @param from    The device the message came from.
	/// @param channel The channel in the legacy encoding (0–15 a channel, 16/17 a zone; plus 18 for a CC, plus 36 for
	///                a program change).
	/// @param note    The note, CC or program; any value, -32768 (all notes off) included.
	/// @return Whether the control in force for @p command on @p from answers the message. The devices that apply are
	///         every device when input differentiation is off, else those whose cable hears @p from.
	[[nodiscard]] bool commandAnswers(deluge::project::GlobalCommand command, const deluge::midi::Device& from,
	                                  int32_t channel, int32_t note) const;

	/// @brief Which param each CC follows, as MIDI follow's lookup reads it.
	/// @return Tables into this object's own arrays: always valid, their contents rewritten by a refresh() that
	///         rebuilds.
	[[nodiscard]] deluge::ui::controls::FollowTables followTables() const;

	/// @brief Rebuilds when the engine fields differ from the copy last resolved.
	void refresh();

private:
	/// The engine fields last resolved.
	struct Sources {
		struct Slot {
			deluge::midi::Device* cable{nullptr};
			bool any_port{false};
			uint8_t channel_or_zone{0};
			uint8_t note_or_cc{0};
			bool operator==(const Slot&) const = default;
		};
		std::array<Slot, deluge::project::kGlobalCommandCount> slots{};
		std::array<std::optional<deluge::project::ParamTarget>, 128> sound{};
		std::array<std::optional<deluge::project::ParamTarget>, 128> global{};
	};

	/// Whether the engine fields equal the copy last resolved, compared in place.
	[[nodiscard]] bool upToDate() const;
	/// Copies the engine fields as the ones resolved.
	void capture();
	void rebuild();

	bool resolved_{false};
	Sources sources_;
	std::vector<AdaptedDevice> devices_;
	std::array<deluge::project::ResolvedTarget, deluge::project::kGlobalCommandCount> commands_; ///< by command
	std::array<std::optional<deluge::project::ParamTarget>, 128> sound_{};
	std::array<std::optional<deluge::project::ParamTarget>, 128> global_{};
};

/// @brief The bindings, refreshed against the engine fields.
/// @return The one instance.
[[nodiscard]] MidiBindings& midiBindings();
