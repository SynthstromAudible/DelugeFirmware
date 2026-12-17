#pragma once
/// @file
/// @brief What the app sent on the host harness's USB-MIDI connection, as USB-MIDI 1.0 packets, and a hosted device
///        whose SysEx replies are collected from it.

#include "io/midi/midi_engine.h"
#include "libdeluge/midi_io.h"
#include "midi/device.h"
#include "midi/endpoint.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

extern "C" void deluge_host_out_flush();

namespace deluge::scenarios::usb_midi {

using Bytes = std::vector<uint8_t>;
using Packet = std::array<uint8_t, 4>;

/// @brief Every packet sent on the attached USB-MIDI connection since the last take, all cables.
inline std::vector<Packet> take_usb() {
	deluge_host_out_flush();
	std::vector<Packet> out;
	std::array<uint8_t, 256> chunk{};
	while (const uint32_t n = deluge_host_usb_midi_out_take(chunk.data(), chunk.size())) {
		for (uint32_t i = 0; i + 4 <= n; i += 4) {
			out.push_back({chunk[i], chunk[i + 1], chunk[i + 2], chunk[i + 3]});
		}
	}
	return out;
}

/// @brief Every packet the app sent to the hosted device in @p slot since the last take, all cables. Sends are
/// timed: each round flushes what is queued into the device's queue, which holds a few packets, and takes them.
inline std::vector<Packet> take_endpoint(uint8_t slot) {
	std::vector<Packet> out;
	std::array<uint8_t, 256> chunk{};
	for (;;) {
		deluge_host_out_flush();
		const size_t before = out.size();
		while (const uint32_t n = deluge_host_usb_endpoint_out_take(slot, chunk.data(), chunk.size())) {
			for (uint32_t i = 0; i + 4 <= n; i += 4) {
				out.push_back({chunk[i], chunk[i + 1], chunk[i + 2], chunk[i + 3]});
			}
		}
		if (out.size() == before) {
			return out;
		}
	}
}

/// @brief A hosted device's details: @p name, @p from cables it sends on and @p to it receives on.
inline DelugeMidiEndpoint endpoint(const char* name, uint8_t from, uint8_t to, uint16_t vendor = 0,
                                   uint16_t product = 0) {
	DelugeMidiEndpoint e{};
	e.vendor_id = vendor;
	e.product_id = product;
	e.cables_from_device = from;
	e.cables_to_device = to;
	const std::string_view text{name};
	const size_t n = std::min(text.size(), sizeof(e.name) - 1);
	std::copy_n(text.data(), n, e.name);
	return e;
}

/// @brief Queues @p packets from the hosted device in @p slot, as one transfer.
inline void endpoint_in(uint8_t slot, const std::vector<Packet>& packets) {
	deluge_host_usb_endpoint_in(slot, packets.front().data(), static_cast<uint32_t>(packets.size()));
}

/// @brief The packets on USB-MIDI cable @p cable.
inline std::vector<Packet> on_cable(const std::vector<Packet>& packets, uint8_t cable) {
	std::vector<Packet> out;
	std::ranges::copy_if(packets, std::back_inserter(out), [cable](const Packet& p) { return (p[0] >> 4) == cable; });
	return out;
}

/// @brief The packets' bytes, four to a packet.
inline Bytes flatten(const std::vector<Packet>& packets) {
	Bytes out;
	for (const Packet& p : packets) {
		out.insert(out.end(), p.begin(), p.end());
	}
	return out;
}

/// @brief The SysEx bytes a run of USB-MIDI 1.0 packets carries (code indexes 0x4 to 0x7), in order.
inline Bytes sysex_bytes(const std::vector<Packet>& packets) {
	Bytes out;
	for (const Packet& p : packets) {
		const uint8_t cin = p[0] & 0x0F;
		const size_t n = cin == 0x4 ? 3 : (cin >= 0x5 && cin <= 0x7) ? cin - 0x4 : 0;
		out.insert(out.end(), p.begin() + 1, p.begin() + 1 + n);
	}
	return out;
}

/// @brief A hosted device a scenario sends requests as: routed to the USB peripheral on its own cable, so its
///        replies come back through the harness's out-take, where `collect` reads them.
class SysexLoopback {
public:
	SysexLoopback(const char* name, uint8_t cable)
	    : endpoint_{midi::EndpointKind::UsbDownstream, name, 0, 0}, device{midi::Device::hosted(endpoint_, 0, false)},
	      cable_{cable} {}
	SysexLoopback(const SysexLoopback&) = delete;
	SysexLoopback& operator=(const SysexLoopback&) = delete;

	/// @brief Attaches the harness's USB connection and routes the device to it.
	void attach() {
		deluge_host_usb_midi_attach(true);
		device.routes().clear();
		(void)device.routes().add({.port = deluge_midi_usb_peripheral_port(), .group = cable_, .may_send = true});
	}

	/// @brief Sends the rest of any SysEx in progress and takes what was sent since the last call (all cables),
	///        keeping each whole reply on this device's cable.
	void collect() {
		for (int32_t pass = 0; pass < kMaxPasses; pass++) {
			midiEngine.pumpOutgoingSysex();
			const std::vector<Packet> taken = take_usb();
			if (taken.empty()) {
				return;
			}
			keep(on_cable(taken, cable_));
		}
	}

	/// The one-port endpoint the device is the port of (declared first: it is built first).
	midi::Endpoint endpoint_;
	midi::Device device;
	std::string lastReply;
	std::vector<std::string> history;
	int32_t replies = 0;

private:
	/// Pump-and-take passes a collect makes at most: more than the largest reply needs.
	static constexpr int32_t kMaxPasses = 64;

	void keep(const std::vector<Packet>& packets) {
		for (const uint8_t byte : sysex_bytes(packets)) {
			if (byte == 0xF0) {
				partial_.clear();
			}
			partial_.push_back(byte);
			if (byte == 0xF7) {
				lastReply.assign(partial_.begin(), partial_.end());
				// Kept in ARRIVAL order, beside `lastReply`: a scenario may queue several requests before any is
				// answered, and the job answering them may run several in a row before the scenario looks again.
				history.push_back(lastReply);
				replies++;
				partial_.clear();
			}
		}
	}

	uint8_t cable_;
	Bytes partial_;
};

} // namespace deluge::scenarios::usb_midi
