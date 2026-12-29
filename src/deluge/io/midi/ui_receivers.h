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

#include "model/project_bridge/param_ids.h"
#include "project/device_settings.h"
#include "project/while_recording.h"

import std.compat;
import deluge.midi.device;
import deluge.host.midi.control;

/// @file
/// @brief What of a received MIDI message is user input: the UI installs the receivers, and the app's receivers hand
/// them learn offers and global commands, so one gate answers a press on the panel and a press by MIDI alike.

class Clip;

namespace deluge::project {
struct ParamAddress;
}

namespace deluge::host::midi::control {

/// @brief What MIDI follow asks of the screen: which clip the UI is holding or showing, whether SHIFT is held, and
/// whether a written param is already on screen.
class FollowView {
public:
	virtual ~FollowView() = default;
	/// @brief The clip the UI is holding or showing: a song pad or an arranger row held, or the clip being edited.
	/// @return The clip, or nullptr when a held arranger row has none or no clip is current.
	[[nodiscard]] virtual Clip* selected_clip() = 0;
	/// @return Whether an arranger row is held, so that no other output is controlled instead.
	[[nodiscard]] virtual bool holding_row() = 0;
	/// @return Whether SHIFT is held: a followed mute or solo takes effect at once.
	[[nodiscard]] virtual bool immediate() = 0;
	/// @brief A followed CC wrote @p address; the view refreshes what shows it.
	/// @param clip     The clip written.
	/// @param address  The param written.
	/// @param knob_pos The value now, as a knob position.
	/// @return Whether the screen shows that very param, so no popup names it.
	[[nodiscard]] virtual bool shows_written_param(Clip* clip, const project::ParamAddress& address,
	                                               int32_t knob_pos) = 0;
	/// @brief A followed CC reached a param that has no value to move here; the view says so, naming the param.
	/// @param param The param.
	virtual void cant_control(const bridge::RuntimeParam& param) = 0;
};

/// @brief The UI's half of what a received MIDI message reaches.
class UiReceivers {
public:
	virtual ~UiReceivers() = default;
	/// @brief Offer the message to MIDI learn.
	/// @param from    The group it arrived on.
	/// @param arrival The message.
	/// @return Whether learn took it; nothing else then sees it.
	virtual bool learn(deluge::midi::GroupRef from, const Arrival& arrival) = 0;
	/// @brief Press or let go a global command: the UI decides, from what is on screen and held, whether it acts, and
	/// calls the engine's half when it does.
	/// @param command The command.
	/// @param edge    Press or release.
	/// @param control The control that hit it (TRANSPOSE reads its note).
	virtual void command(project::GlobalCommand command, Edge edge, const Control& control) = 0;
	/// @brief Press or let go a mapped target (a section launch, a clip mute): the UI says whether SHIFT makes it
	/// immediate.
	/// @param target The target.
	/// @param edge   Press or release.
	virtual void mapping(const Target& target, Edge edge) = 0;
	/// @return What MIDI follow reads of the screen.
	[[nodiscard]] virtual FollowView& follow_view() = 0;
	/// @return What a value a MIDI message moves does while its lane records: with SHIFT held, it deletes the lane's
	///         automation.
	[[nodiscard]] virtual project::WhileRecording while_recording() = 0;
	/// @brief A received note reached the current clip's instrument with incoming-note highlights on: the keyboard
	/// lights it.
	/// @param note  The note.
	/// @param value Its velocity, or 0 for its note-off.
	virtual void incoming_note(int32_t note, uint8_t value) = 0;
	/// @brief A note a norns grid sent (channel-matched to the MIDI clip on the keyboard in the norns layout) sets a
	/// pad's brightness.
	/// @param note  The note.
	/// @param value Its velocity, or 0 for its note-off.
	virtual void norns_note(int32_t note, uint8_t value) = 0;
};

/// @brief Install the UI's receivers.
/// @param receivers The receivers; nullptr drops MIDI user input (nothing is offered to learn, no command acts).
void set_ui_receivers(UiReceivers* receivers);

/// @brief The UI's receivers.
/// @return The installed receivers, or nullptr.
UiReceivers* ui_receivers();

/// @brief What a value a MIDI message moves into an instrument's own lanes (its expression) does while the lane
/// records, as the UI's receivers answer it.
/// @return Their answer; with none installed, Record: no UI holds SHIFT.
[[nodiscard]] project::WhileRecording midi_while_recording();

} // namespace deluge::host::midi::control
