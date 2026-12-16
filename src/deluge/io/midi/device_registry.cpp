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

#include "io/midi/device_registry.h"

#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "midi/device.h"
#include "midi/device_id.h"
#include "util/containers.h"
#include "util/exceptions.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace deluge::midi {
namespace {

// More handles than a 32-bit address space holds hosted cables, so `id_of` never runs out of them on the device.
#if defined(__arm__)
static_assert(sizeof(void*) <= sizeof(DeviceId::value));
#endif

/// The hosted cables named, in the order their handles were given.
deluge::fast_vector<deluge::midi::Device*>& hosted() {
	static deluge::fast_vector<deluge::midi::Device*> table;
	return table;
}

[[nodiscard]] DeviceId hosted_id(size_t index) {
	return DeviceId{static_cast<uint32_t>(kFirstHosted.value + index)};
}

} // namespace

DeviceId id_of(const deluge::midi::Device& cable) {
	if (&cable == &MIDIDeviceManager::dinMIDIPorts) {
		return kDin;
	}
	if (&cable == &MIDIDeviceManager::upstreamUSBMIDICable1) {
		return kUpstreamUsb1;
	}
	if (&cable == &MIDIDeviceManager::upstreamUSBMIDICable2) {
		return kUpstreamUsb2;
	}
	if (&cable == &MIDIDeviceManager::upstreamUSBMIDICable3) {
		return kUpstreamUsb3;
	}
	deluge::fast_vector<deluge::midi::Device*>& table = hosted();
	if (const auto at = std::ranges::find(table, &cable); at != table.end()) {
		return hosted_id(at - table.begin());
	}
	try {
		// The one place a `const deluge::midi::Device&` (the scenes' learn paths hold it const) becomes the mutable
		// pointer the legacy writes `cable_of` serves need. Every cable is a mutable object, so the cast is sound.
		table.push_back(const_cast<deluge::midi::Device*>(&cable));
	} catch (deluge::exception&) {
		return {};
	}
	return hosted_id(table.size() - 1);
}

deluge::midi::Device* cable_of(DeviceId id) {
	if (id == kDin) {
		return &MIDIDeviceManager::dinMIDIPorts;
	}
	if (id == kUpstreamUsb1) {
		return &MIDIDeviceManager::upstreamUSBMIDICable1;
	}
	if (id == kUpstreamUsb2) {
		return &MIDIDeviceManager::upstreamUSBMIDICable2;
	}
	if (id == kUpstreamUsb3) {
		return &MIDIDeviceManager::upstreamUSBMIDICable3;
	}
	const deluge::fast_vector<deluge::midi::Device*>& table = hosted();
	if (id.value < kFirstHosted.value || id.value - kFirstHosted.value >= table.size()) {
		return nullptr;
	}
	return table[id.value - kFirstHosted.value];
}

} // namespace deluge::midi
