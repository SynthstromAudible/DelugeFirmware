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

module deluge.midi.device;
import std.compat;

import deluge.midi.protocol;

namespace deluge::midi {

bool Routes::add(Route route) {
	const auto same = [&](const Route& r) { return r.port == route.port && r.group == route.group; };
	const auto used = std::span{routes_.data(), count_};
	if (const auto it = std::ranges::find_if(used, same); it != used.end()) {
		*it = route;
		return true;
	}
	if (count_ == kMaxRoutes) {
		return false;
	}
	routes_[count_++] = route;
	std::ranges::sort(std::span{routes_.data(), count_}, [](const Route& a, const Route& b) {
		return std::pair{a.port, a.group} < std::pair{b.port, b.group};
	});
	return true;
}

void Routes::remove_on(uint8_t port) {
	const std::span used{routes_.data(), count_};
	const auto removed = std::ranges::remove_if(used, [port](const Route& r) { return r.port == port; });
	count_ = static_cast<size_t>(removed.begin() - used.begin());
}

Device Device::upstream(const Endpoint& computer, UpstreamPort port, bool thru) {
	Device device{DeviceKind::UsbUpstream, computer, static_cast<uint8_t>(port), thru};
	device.upstream_port_ = port;
	if (port == UpstreamPort::Mpe) {
		device.config_ = ExpressionConfig::mpe_port();
	}
	device.settings_.receive_clock = port == UpstreamPort::Midi;
	return device;
}

Device Device::hosted(const Endpoint& endpoint, uint8_t port, bool thru) {
	Device device{DeviceKind::UsbDownstream, endpoint, port, thru};
	device.refresh_name();
	return device;
}

void Device::refresh_name() {
	if (endpoint_->kind() == EndpointKind::UsbDownstream) {
		name_ = endpoint_->port_display_name(port_);
	}
}

void refresh_port_names(const Endpoint& endpoint) {
	for (Device* device : endpoint.ports()) {
		if (device != nullptr) {
			device->refresh_name();
		}
	}
}

} // namespace deluge::midi
