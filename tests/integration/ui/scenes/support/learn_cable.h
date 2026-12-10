#pragma once
/// @file
/// @brief A hosted USB cable a spec's MIDI learn takes its device from, registered once with the device manager.

#include "io/midi/cable_types/usb_hosted.h"
#include "io/midi/midi_device_manager.h"

#include <cstddef>
#include <cstdint>

namespace deluge::ui::test {

/// @brief A hosted cable that sends nothing and saves nothing.
struct LearnCable final : ::MIDICableUSBHosted {
	LearnCable() { name = "LEARN"; }
	void writeToFlash(uint8_t*) override {}
	char const* getDisplayName() override { return "LEARN"; }
	void sendMessage(deluge::midi::Message) override {}
	void sendSysex(const uint8_t*, int32_t) override {}
	[[nodiscard]] size_t sendBufferSpace() const override { return 0; }

protected:
	void writeReferenceAttributesToFile(Serializer&) override {}
};

/// @return The one learn cable, the device manager knowing it.
inline LearnCable& learn_cable() {
	static LearnCable cable;
	static const bool registered = [] {
		MIDIDeviceManager::hostedMIDIDevices.push_back(&cable);
		return true;
	}();
	(void)registered;
	return cable;
}

} // namespace deluge::ui::test
