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

#include "io/midi/device_specific/launch_control_xl_sysex.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/settings/runtime_feature_settings.h"
#include <cstdint>
#include <optional>

/// A Novation Launch Control XL (MK1/MK2), whose mute / solo buttons this lights for MIDI Follow's Track1-8
/// channels. Plugged into the Deluge, it's known by its USB ID. Through a computer, it's
/// known by its reply to the identity request
class MIDIDeviceLaunchControlXL final : public SpecificMidiDevice {
public:
	using SpecificMidiDevice::SpecificMidiDevice;

	static bool matchesVendorProduct(uint16_t vendor_id, uint16_t product_id) {
		return vendor_id == 0x1235 && product_id == 0x0061;
	}
	/// Whether its community feature is on
	static bool isEnabled() { return runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::LaunchControlXLFeedback); }
	void hookOnConnected() override;
	void hookOnChangeTrackState() override;

private:
	/// Set both rows of buttons' LEDs, in every template so whichever is selected shows them
	void sendLEDs(launch_control_xl::Columns const& columns);

	std::optional<launch_control_xl::Columns> last_sent; // Empty to send whatever it is
};
