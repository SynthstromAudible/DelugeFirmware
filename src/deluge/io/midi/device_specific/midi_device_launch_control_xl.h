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

#include "io/midi/cable_types/usb_hosted.h"
#include "io/midi/device_specific/launch_control_xl_sysex.h"
#include <cstdint>

/// A Novation Launch Control XL (MK2), whose mute / solo buttons MIDI Follow lights
/// (MidiFollow::trackFeedbackChanged()). Plugged into the Deluge, it's one of these, known by its USB ID. Through a
/// computer, it's whatever answers the identity request on USB port 3, the SysEx port
class MIDIDeviceLaunchControlXL final : public MIDICableUSBHosted {
public:
	static bool matchesVendorProduct(uint16_t vendor_id, uint16_t product_id) {
		return vendor_id == 0x1235 && product_id == 0x0061;
	}
	void hookOnConnected() override;

	/// The cable to a connected unit, or null if there's none
	static MIDICable* findConnected();
	/// Set both rows of buttons' LEDs, in every template so whichever is selected shows them
	static void sendLEDs(MIDICable& cable, launch_control_xl::Columns const& columns);

	/// While the community feature is on, ask for a unit through the computer every so often until one answers, as the
	/// computer may only start passing MIDI on to it later. Called every 100 ms
	static void searchUpstream();
	/// A unit answered. Its reply can come in on any port, but it's port 3 which reached it
	static void foundUpstream();
	/// The computer was connected or disconnected, so search again
	static void forgetUpstream() { found_upstream = false; }

private:
	static bool found_upstream;
};
