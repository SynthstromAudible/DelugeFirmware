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
/// @brief Received channel-voice MIDI for tests, as the app's input hands it to the dispatch: each builds the message
///        and calls PlaybackHandler::dispatchReceivedMidi, the one way received MIDI enters the app.

#include "gui/ui/shell_guest_services.h"
#include "playback/playback_handler.h"

#include <cstdint>

import deluge.midi.device;
import deluge.midi.wire;

namespace deluge::test::received {

/// @brief A note-on (velocity 0 is a note-off, as on the wire) or a note-off on @p channel.
/// @param thru Cleared by a receiver that keeps the message from MIDI thru.
inline void note(midi::GroupRef from, bool on, uint8_t channel, uint8_t note, uint8_t velocity, bool* thru) {
	deluge::gui::ui::installUiReceivers();
	playbackHandler.dispatchReceivedMidi(
	    from, on ? midi::Message::note_on(channel, note, velocity) : midi::Message::note_off(channel, note, velocity),
	    thru);
}

/// @brief A CC on @p channel; CC 123 at 0 is all notes off.
/// @param thru Cleared by a receiver that keeps the message from MIDI thru.
inline void cc(midi::GroupRef from, uint8_t channel, uint8_t number, uint8_t value, bool* thru) {
	deluge::gui::ui::installUiReceivers();
	playbackHandler.dispatchReceivedMidi(from, midi::Message::control_change(channel, number, value), thru);
}

/// @brief A program change on @p channel.
inline void program_change(midi::GroupRef from, uint8_t channel, uint8_t program) {
	deluge::gui::ui::installUiReceivers();
	bool thru = false;
	playbackHandler.dispatchReceivedMidi(from, midi::Message::program_change(channel, program), &thru);
}

/// @brief A pitch bend on @p channel, its 14 bits as @p lsb and @p msb.
/// @param thru Cleared by a receiver that keeps the message from MIDI thru.
inline void pitch_bend(midi::GroupRef from, uint8_t channel, uint8_t lsb, uint8_t msb, bool* thru) {
	deluge::gui::ui::installUiReceivers();
	playbackHandler.dispatchReceivedMidi(
	    from, midi::Message{.kind = midi::Kind::PitchBend, .channel = channel, .data1 = lsb, .data2 = msb}, thru);
}

} // namespace deluge::test::received
