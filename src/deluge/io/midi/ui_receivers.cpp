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

#include "io/midi/ui_receivers.h"
#include "project/while_recording.h"

namespace deluge::host::midi::control {
namespace {
UiReceivers* installed_ui_receivers = nullptr;
} // namespace

void set_ui_receivers(UiReceivers* receivers) {
	installed_ui_receivers = receivers;
}

UiReceivers* ui_receivers() {
	return installed_ui_receivers;
}

project::WhileRecording midi_while_recording() {
	return installed_ui_receivers != nullptr ? installed_ui_receivers->while_recording()
	                                         : project::WhileRecording::Record;
}

} // namespace deluge::host::midi::control
