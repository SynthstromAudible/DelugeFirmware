#pragma once
/// @file
/// @brief A hosted USB cable a spec's MIDI learn takes its device from, registered once with the device manager.

#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "support/spec_device.h"

#include <cstddef>
#include <cstdint>

namespace deluge::ui::test {

/// @brief A hosted cable that sends nothing and saves nothing.
struct LearnCable final : SpecDevice {
	LearnCable() : SpecDevice("LEARN") {}
};

/// @return The one learn cable, the device manager knowing it.
inline LearnCable& learn_cable() {
	static LearnCable cable;
	static const bool registered = [] {
		MIDIDeviceManager::hostedEndpoints.push_back(&cable.own_endpoint);
		return true;
	}();
	(void)registered;
	return cable;
}

} // namespace deluge::ui::test
