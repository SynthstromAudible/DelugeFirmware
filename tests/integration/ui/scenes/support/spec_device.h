#pragma once
/// @file
/// @brief A MIDI device a spec owns: a hosted device by a name, routed nowhere, so it sends nothing and has no room.

#include "io/midi/midi_engine.h"
#include "midi/device.h"

#include <cstdint>

namespace deluge::ui::test {

/// @brief A hosted device named @p name (its display name too), with the thru the app gives a device it makes.
struct SpecDevice : midi::Device {
	explicit SpecDevice(const char* name, uint16_t vendor_id = 0, uint16_t product_id = 0)
	    : midi::Device{midi::Device::hosted(name, vendor_id, product_id, 0, midiEngine.midiThru)} {}
};

} // namespace deluge::ui::test
