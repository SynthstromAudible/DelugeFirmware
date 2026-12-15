#pragma once
/// @file
/// @brief A MIDI device a spec owns: a hosted device by a name, routed nowhere, so it sends nothing and has no room.

#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "midi/device.h"
#include "midi/endpoint.h"
#include "support/midi_live_group.h"

#include <algorithm>
#include <cstdint>

namespace deluge::ui::test {

/// @brief The one-port endpoint a SpecDevice is the port of, built before it.
struct SpecEndpoint {
	midi::Endpoint own_endpoint;
};

/// @brief A hosted device named @p name (its display name too: its endpoint's one port), with the thru the app gives a
/// device it makes. It is its endpoint's port 0; register `own_endpoint` for the device manager to know it.
struct SpecDevice : SpecEndpoint, midi::Device {
	explicit SpecDevice(const char* name, uint16_t vendor_id = 0, uint16_t product_id = 0)
	    : SpecEndpoint{midi::Endpoint{midi::EndpointKind::UsbDownstream, name, vendor_id, product_id}},
	      midi::Device{midi::Device::hosted(own_endpoint, 0, midiEngine.midiThru)} {
		own_endpoint.set_port(0, this);
		refresh_name();
	}
	~SpecDevice() { ::deluge::test::forget_spare(*this); }
	SpecDevice(const SpecDevice&) = delete;
	SpecDevice& operator=(const SpecDevice&) = delete;
};

/// @brief @p device plugged in for this scope: its endpoint in the device manager's hosted list, so the app's MIDI
/// settings see it (a capture keeps its settings), and out again at the scope's end.
class PluggedIn {
public:
	explicit PluggedIn(SpecDevice& device) : endpoint_{&device.own_endpoint} {
		MIDIDeviceManager::hostedEndpoints.push_back(endpoint_);
	}
	~PluggedIn() {
		auto& list = MIDIDeviceManager::hostedEndpoints;
		if (const auto found = std::ranges::find(list, endpoint_); found != list.end()) {
			list.erase(found);
		}
	}
	PluggedIn(const PluggedIn&) = delete;
	PluggedIn& operator=(const PluggedIn&) = delete;

private:
	midi::Endpoint* endpoint_;
};

} // namespace deluge::ui::test
