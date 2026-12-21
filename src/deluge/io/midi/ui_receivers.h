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

#include "control/midi_dispatch.h"
#include "project/device_settings.h"

import std.compat;
import deluge.midi.device;

/// @file
/// @brief What of a received MIDI message is user input: the UI installs the receivers, and the app's receivers hand
/// them learn offers and global commands, so one gate answers a press on the panel and a press by MIDI alike.

namespace deluge::control {

/// @brief The UI's half of what a received MIDI message reaches.
class UiReceivers {
public:
	virtual ~UiReceivers() = default;
	/// @brief Offer the message to MIDI learn.
	/// @param from    The group it arrived on.
	/// @param arrival The message.
	/// @return Whether learn took it; nothing else then sees it.
	virtual bool learn(midi::GroupRef from, const Arrival& arrival) = 0;
	/// @brief Press or let go a global command: the UI decides, from what is on screen and held, whether it acts, and
	/// calls the engine's half when it does.
	/// @param command The command.
	/// @param edge    Press or release.
	/// @param control The control that hit it (TRANSPOSE reads its note).
	virtual void command(project::GlobalCommand command, Edge edge, const Control& control) = 0;
};

/// @brief Install the UI's receivers.
/// @param receivers The receivers; nullptr drops MIDI user input (nothing is offered to learn, no command acts).
void set_ui_receivers(UiReceivers* receivers);

/// @brief The UI's receivers.
/// @return The installed receivers, or nullptr.
UiReceivers* ui_receivers();

} // namespace deluge::control
