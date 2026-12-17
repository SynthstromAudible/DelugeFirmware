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

#include "midi/device.h"
#include "midi/endpoint.h"
#include "midi/message.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/group_protocol.h"
#include "midi/protocol/mpe_zones.h"

#include <array>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include <cppspec.hpp>

namespace deluge::midi {
/// A failed comparison prints its routes.
std::ostream& operator<<(std::ostream& out, const Route& route) {
	return out << "{" << int{route.port} << "," << int{route.group} << "," << route.may_send << "}";
}
/// A failed comparison prints its policy.
std::ostream& operator<<(std::ostream& out, const PortPolicy& policy) {
	return out << "{" << int{static_cast<uint8_t>(policy.sends)} << "," << int{static_cast<uint8_t>(policy.hears)}
	           << "}";
}
} // namespace deluge::midi

using namespace deluge::midi;

namespace {

/// An endpoint for specs whose hosted device's identity does not matter.
Endpoint g_endpoint{EndpointKind::UsbDownstream, "x", 1, 2};
Endpoint g_computer{EndpointKind::UsbUpstream, "Computer", 0, 0};
Endpoint g_din{EndpointKind::Din, "DIN", 0, 0};

/// @p endpoint with a device made for each of @p count ports, named.
std::vector<Device> ports_of(Endpoint& endpoint, uint8_t count) {
	std::vector<Device> ports;
	ports.reserve(count);
	for (uint8_t port = 0; port < count; port++) {
		ports.push_back(Device::hosted(endpoint, port, false));
	}
	for (uint8_t port = 0; port < count; port++) {
		endpoint.set_port(port, &ports[port]);
	}
	refresh_port_names(endpoint);
	return ports;
}

std::vector<Route> routes_of(const Device& device) {
	return {device.routes().entries().begin(), device.routes().entries().end()};
}

} // namespace

// clang-format off
describe device("device", $ {
	it("builds each kind as today's cables are constructed", _ {
		const Device mpe = Device::upstream(g_computer, UpstreamPort::Mpe, false);
		expect(mpe.expression_config().zones(Direction::In).lower_last_member()).to_equal(uint8_t{7});
		expect(mpe.expression_config().zones(Direction::In).upper_last_member()).to_equal(uint8_t{8});
		expect(mpe.expression_config().zones(Direction::Out).lower_last_member()).to_equal(uint8_t{7});
		expect(mpe.expression_config().zones(Direction::Out).upper_last_member()).to_equal(uint8_t{8});
		expect(mpe.settings().receive_clock).to_equal(false);

		const Device midi = Device::upstream(g_computer, UpstreamPort::Midi, false);
		expect(midi.expression_config().zones(Direction::In).lower_last_member()).to_equal(uint8_t{0});
		expect(midi.expression_config().zones(Direction::In).upper_last_member()).to_equal(uint8_t{15});
		expect(midi.settings().receive_clock).to_equal(true);

		const Device sysex = Device::upstream(g_computer, UpstreamPort::Sysex, false);
		expect(sysex.settings().receive_clock).to_equal(false);

		const Device din = Device::din(g_din, true);
		expect(din.settings().thru).to_equal(true);
		expect(din.kind()).to_equal(DeviceKind::Din);
		expect(din.endpoint().kind()).to_equal(EndpointKind::Din);
		expect(din.vendor_id()).to_equal(uint16_t{0});
		expect(din.product_id()).to_equal(uint16_t{0});
		expect(din.name()).to_equal(std::string{});
		// The kinds name the direction from the Deluge, as USB hubs say it
		expect(Device::upstream(g_computer, UpstreamPort::Sysex, false).kind()).to_equal(DeviceKind::UsbUpstream);
		expect(Device::hosted(g_endpoint, 0, false).kind()).to_equal(DeviceKind::UsbDownstream);
		expect(g_computer.kind()).to_equal(EndpointKind::UsbUpstream);

		Endpoint lumi_keys{EndpointKind::UsbDownstream, "Lumi", 0x2af4, 0xe00};
		Device lumi = Device::hosted(lumi_keys, 0, false);
		lumi_keys.set_port(0, &lumi);
		refresh_port_names(lumi_keys);
		expect(lumi.kind()).to_equal(DeviceKind::UsbDownstream);
		expect(&lumi.endpoint()).to_equal(static_cast<const Endpoint*>(&lumi_keys));
		expect(int{lumi.port()}).to_equal(0);
		expect(lumi.vendor_id()).to_equal(uint16_t{0x2af4});
		expect(lumi.product_id()).to_equal(uint16_t{0xe00});
		expect(lumi.name()).to_equal(std::string{"Lumi"});
	});

	it("wants a channel message outside the output zones' member channels", _ {
		for (Device device : {Device::din(g_din, false), Device::upstream(g_computer, UpstreamPort::Midi, false),
		                      Device::hosted(g_endpoint, 0, false)}) {
			expect(wants_output(device, Message::note_on(3, 60, 100), std::nullopt)).to_equal(true);
			(void)device.expression_config().set_zones(Direction::Out, 5, 15);
			expect(wants_output(device, Message::note_on(3, 60, 100), std::nullopt)).to_equal(false);
			expect(wants_output(device, Message::note_on(6, 60, 100), std::nullopt)).to_equal(true);
			expect(wants_output(device, Message::note_on(5, 60, 100), std::nullopt)).to_equal(false);
			(void)device.expression_config().set_zones(Direction::Out, 0, 10);
			expect(wants_output(device, Message::note_on(12, 60, 100), std::nullopt)).to_equal(false);
			expect(wants_output(device, Message::note_on(9, 60, 100), std::nullopt)).to_equal(true);
			expect(wants_output(device, Message::note_on(10, 60, 100), std::nullopt)).to_equal(false);
		}
	});

	it("wants a zone's messages only while that output zone is on", _ {
		Device device = Device::upstream(g_computer, UpstreamPort::Midi, false);
		expect(wants_output(device, Message::note_on(1, 60, 100), Zone::Lower)).to_equal(false);
		expect(wants_output(device, Message::note_on(1, 60, 100), Zone::Upper)).to_equal(false);
		(void)device.expression_config().set_zones(Direction::Out, 4, 15);
		expect(wants_output(device, Message::note_on(1, 60, 100), Zone::Lower)).to_equal(true);
		expect(wants_output(device, Message::note_on(1, 60, 100), Zone::Upper)).to_equal(false);
		(void)device.expression_config().set_zones(Direction::Out, 0, 11);
		expect(wants_output(device, Message::note_on(1, 60, 100), Zone::Upper)).to_equal(true);
	});

	it("sends system messages to DIN always and to USB only with clock out on", _ {
		Device din = Device::din(g_din, false);
		Device upstream = Device::upstream(g_computer, UpstreamPort::Midi, false);
		Device hosted = Device::hosted(g_endpoint, 0, false);
		for (Device* device : {&din, &upstream, &hosted}) {
			device->settings().send_clock = false;
		}
		expect(wants_output(din, Message::clock(), std::nullopt)).to_equal(true);
		expect(wants_output(upstream, Message::clock(), std::nullopt)).to_equal(false);
		expect(wants_output(hosted, Message::clock(), std::nullopt)).to_equal(false);
		upstream.settings().send_clock = true;
		hosted.settings().send_clock = true;
		expect(wants_output(upstream, Message::clock(), std::nullopt)).to_equal(true);
		expect(wants_output(hosted, Message::clock(), std::nullopt)).to_equal(true);
	});

	it("keeps routes ordered by port, replacing one with the same port and group", _ {
		Device device = Device::hosted(g_endpoint, 0, false);
		expect(device.routes().add({.port = 9, .group = 0, .may_send = true})).to_equal(true);
		expect(device.routes().add({.port = 3, .group = 0, .may_send = false})).to_equal(true);
		expect(routes_of(device)).to_equal(std::vector<Route>{{3, 0, false}, {9, 0, true}});
		expect(device.routes().add({.port = 3, .group = 0, .may_send = true})).to_equal(true);
		expect(routes_of(device)).to_equal(std::vector<Route>{{3, 0, true}, {9, 0, true}});
		device.routes().remove_on(3);
		expect(routes_of(device)).to_equal(std::vector<Route>{{9, 0, true}});
		device.routes().clear();
		for (uint8_t port = 0; port < Routes::kMaxRoutes; port++) {
			expect(device.routes().add({.port = port, .group = 0, .may_send = true})).to_equal(true);
		}
		expect(device.routes().add({.port = 100, .group = 0, .may_send = true})).to_equal(false);
		expect(device.routes().entries().size()).to_equal(Routes::kMaxRoutes);
	});

	it("names a one-port endpoint's device by the endpoint", _ {
		Endpoint keys{EndpointKind::UsbDownstream, "Keys", 1, 2};
		const std::vector<Device> ports = ports_of(keys, 1);
		expect(ports[0].name()).to_equal(std::string{"Keys"});
	});

	it("numbers a many-port endpoint's devices without jack names", _ {
		Endpoint sq1{EndpointKind::UsbDownstream, "SQ-1", 1, 2};
		const std::vector<Device> ports = ports_of(sq1, 2);
		expect(ports[0].name()).to_equal(std::string{"SQ-1 1"});
		expect(ports[1].name()).to_equal(std::string{"SQ-1 2"});
	});

	it("uses distinct jack names, prefixed with the endpoint's unless they start with it", _ {
		Endpoint sq1{EndpointKind::UsbDownstream, "SQ-1", 1, 2};
		const std::array<std::string_view, 2> jacks{"sq-1 MIDI", "Sync"};
		sq1.set_jack_names(jacks);
		const std::vector<Device> ports = ports_of(sq1, 2);
		expect(ports[0].name()).to_equal(std::string{"sq-1 MIDI"});
		expect(ports[1].name()).to_equal(std::string{"SQ-1 Sync"});
	});

	it("keeps the jack names of the ports a device reports when a saved reference adds a port past them", _ {
		Endpoint sq1{EndpointKind::UsbDownstream, "SQ-1", 1, 2};
		const std::array<std::string_view, 2> jacks{"MIDI", "Sync"};
		sq1.set_jack_names(jacks);
		const std::vector<Device> ports = ports_of(sq1, 3); // port 3 named by a song, not on the device
		expect(ports[0].name()).to_equal(std::string{"SQ-1 MIDI"});
		expect(ports[1].name()).to_equal(std::string{"SQ-1 Sync"});
		expect(ports[2].name()).to_equal(std::string{"SQ-1 3"});
	});

	it("names the ports of an endpoint with no name by their jacks or numbers alone", _ {
		Endpoint unnamed{EndpointKind::UsbDownstream, "", 1, 2};
		const std::vector<Device> numbered = ports_of(unnamed, 2);
		expect(numbered[1].name()).to_equal(std::string{"2"});
		Endpoint jacked{EndpointKind::UsbDownstream, "", 1, 3};
		const std::array<std::string_view, 2> jacks{"MIDI", "Sync"};
		jacked.set_jack_names(jacks);
		const std::vector<Device> named = ports_of(jacked, 2);
		expect(named[1].name()).to_equal(std::string{"Sync"});
	});

	it("numbers ports when jack names repeat or are empty", _ {
		Endpoint box{EndpointKind::UsbDownstream, "Box", 1, 2};
		const std::array<std::string_view, 3> jacks{"MIDI", "MIDI", ""};
		box.set_jack_names(jacks);
		const std::vector<Device> ports = ports_of(box, 3);
		expect(ports[1].name()).to_equal(std::string{"Box 2"});
		expect(ports[2].name()).to_equal(std::string{"Box 3"});
	});

	it("knows sibling ports of one endpoint only", _ {
		Endpoint a{EndpointKind::UsbDownstream, "Twin", 1, 2};
		Endpoint b{EndpointKind::UsbDownstream, "Twin", 1, 2};
		const std::vector<Device> as = ports_of(a, 2);
		const std::vector<Device> bs = ports_of(b, 1);
		expect(same_endpoint(as[0], as[1])).to_equal(true);
		expect(same_endpoint(as[0], bs[0])).to_equal(false);
		Endpoint other_din{EndpointKind::Din, "DIN", 0, 0};
		expect(same_endpoint(Device::din(g_din, false), Device::din(other_din, false))).to_equal(false);
		expect(same_endpoint(Device::din(g_din, false), as[0])).to_equal(false);
	});

	it("matches_input_port_bound_hears_its_port_only", _ {
		Endpoint sq1{EndpointKind::UsbDownstream, "SQ-1", 1, 2};
		const std::vector<Device> ports = ports_of(sq1, 2);
		expect(matches_input(&ports[0], false, ports[0])).to_equal(true);
		expect(matches_input(&ports[0], false, ports[1])).to_equal(false);
	});

	it("matches_input_any_port_hears_siblings", _ {
		Endpoint sq1{EndpointKind::UsbDownstream, "SQ-1", 1, 2};
		const std::vector<Device> ports = ports_of(sq1, 2);
		expect(matches_input(&ports[0], true, ports[1])).to_equal(true);
		expect(matches_input(&ports[1], true, ports[0])).to_equal(true);
	});

	it("matches_input_any_port_not_other_endpoints", _ {
		Endpoint a{EndpointKind::UsbDownstream, "Twin", 1, 2};
		Endpoint b{EndpointKind::UsbDownstream, "Other", 1, 3};
		const std::vector<Device> as = ports_of(a, 1);
		const std::vector<Device> bs = ports_of(b, 1);
		Device din = Device::din(g_din, false);
		expect(matches_input(&as[0], true, bs[0])).to_equal(false);
		expect(matches_input(&din, true, as[0])).to_equal(false);
	});

	it("matches_input_unbound_hears_all", _ {
		Endpoint sq1{EndpointKind::UsbDownstream, "SQ-1", 1, 2};
		const std::vector<Device> ports = ports_of(sq1, 1);
		expect(matches_input(nullptr, false, ports[0])).to_equal(true);
		expect(matches_input(nullptr, true, Device::din(g_din, false))).to_equal(true);
	});

	it("gives a port its endpoint's policy for that port", _ {
		Endpoint e{EndpointKind::UsbDownstream, "X", 1, 2};
		e.set_policy(1, {.sends = Sends::RepliesOnly, .hears = Hears::SysexOnly});
		const Device second = Device::hosted(e, 1, false);
		const Device first = Device::hosted(e, 0, false);
		expect(second.policy()).to_equal(PortPolicy{.sends = Sends::RepliesOnly, .hears = Hears::SysexOnly});
		expect(first.policy()).to_equal(PortPolicy{});
	});

	it("sets one policy on every port", _ {
		Endpoint e{EndpointKind::UsbDownstream, "X", 1, 2};
		e.set_policies({.sends = Sends::Nothing});
		expect(e.policy(0)).to_equal(PortPolicy{.sends = Sends::Nothing, .hears = Hears::Everything});
		expect(e.policy(15)).to_equal(PortPolicy{.sends = Sends::Nothing, .hears = Hears::Everything});
	});

	it("gives DIN the default policy", _ {
		expect(Device::din(g_din, false).policy()).to_equal(PortPolicy{});
	});

	it("leaves a computer endpoint's ports their own names", _ {
		Endpoint computer{EndpointKind::UsbUpstream, "Computer", 0, 0};
		const std::array<std::string_view, 2> jacks{"Deluge MIDI", "Deluge MPE"};
		computer.set_jack_names(jacks);
		Device port = Device::hosted(computer, 1, false);
		port.refresh_name();
		expect(port.name()).to_equal(std::string{});
	});

	it("names a received message's device and the group it arrived on", _ {
		Device device = Device::din(g_din, false);
		GroupProtocol live;
		const GroupRef from{device, live};
		expect(&from.device()).to_equal(&device);
		expect(&from.group()).to_equal(&live);
		expect(from.reply_route().has_value()).to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(device);
