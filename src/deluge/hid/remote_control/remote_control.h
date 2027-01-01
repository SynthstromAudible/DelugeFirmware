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

#include <cstddef>
#include <cstdint>

// Lets a computer work the Deluge's pads, buttons and encoders with SysEx, as if by hand (remote_input.h has the
// messages), and shows it the pads and LEDs (panel.h). With the display mirror (hid_sysex.h), that's a Deluge in a
// browser: contrib/remote_control.
// Only while the community feature setting's on: anything that can send the Deluge MIDI could otherwise work it.

class MIDICable;

namespace deluge::hid::remote_control {

/// data is from the remote_input.h Command on
void sysexReceived(MIDICable& cable, uint8_t const* data, size_t length);

enum class Result : uint8_t { NOTHING, DONE, LATER };

/// Does the next thing the computer's asked for. LATER means not until the card routine's finished. sendPadOrButton
/// takes a control as the PIC numbers them, and returns false if that has to wait
Result doNext(bool (*sendPadOrButton)(uint8_t picValue, bool on));

/// Sends the computer what's changed on the pads and LEDs, if it's asked for that. Call regularly
void sendPanel();

/// Whether the computer's holding a pad or button. The PIC doesn't know about those
bool isPadHeld(int32_t x, int32_t y);
bool isButtonHeld(uint8_t button);

} // namespace deluge::hid::remote_control
