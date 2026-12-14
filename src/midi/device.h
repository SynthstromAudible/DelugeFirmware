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
/// @file
/// @brief A MIDI device as a person configures it and a song names it (L4): its kind and identity, its settings, its
///        protocol state, its output routes, and the output filter over them. Plain data; the engine does the sending.

#include "midi/device_settings.h"
#include "midi/endpoint.h"
#include "midi/message.h"
#include "midi/protocol/group_protocol.h"
#include "midi/protocol/mpe_zones.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace deluge::midi {

/// @brief What a device is attached through, named by the direction from the Deluge as USB hubs say it: DIN; upstream,
///        a port of what the Deluge is plugged into over USB (a computer, a tablet); downstream, a USB device plugged
///        into the Deluge. (The device ABI names the Deluge's own role instead: its usb_peripheral port is upstream.)
enum class DeviceKind : uint8_t { Din, UsbUpstream, UsbDownstream };

/// @brief Which of the Deluge's own USB ports an upstream device is: port 1 (cable 0), port 2 (cable 1, MPE) or port 3
/// (cable 2, SysEx).
enum class UpstreamPort : uint8_t { Midi, Mpe, Sysex };

/// @brief One place a device's output goes: an ABI port (a libdeluge `DelugeMidiPort`) and the group on it.
struct Route {
	uint8_t port = 0;
	uint8_t group = 0;
	/// The connection can carry output on this cable; whether the Deluge sends is the port's policy.
	bool may_send = true;
	constexpr bool operator==(const Route&) const = default;
};

/// @brief A device's output routes, ordered by port then group: the first is where SysEx and buffer space go.
class Routes {
public:
	static constexpr size_t kMaxRoutes = 8;

	[[nodiscard]] constexpr std::span<const Route> entries() const { return {routes_.data(), count_}; }

	/// @brief Adds @p route, replacing one with the same port and group. False, adding nothing, when full.
	constexpr bool add(Route route) {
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
	/// @brief Removes every route on @p port (it went away).
	constexpr void remove_on(uint8_t port) {
		const std::span used{routes_.data(), count_};
		const auto removed = std::ranges::remove_if(used, [port](const Route& r) { return r.port == port; });
		count_ = static_cast<size_t>(removed.begin() - used.begin());
	}
	constexpr void clear() { count_ = 0; }

private:
	std::array<Route, kMaxRoutes> routes_{};
	size_t count_ = 0;
};

/// @brief A device's connection state: which connected-device slots it is attached through, and what is pending since.
struct Connection {
	uint8_t slots = 0;             ///< One bit per connected-device slot (DIN: always 1).
	uint8_t mcm_countdown = 0;     ///< Routines until the output zones are announced after a USB connection (0: none).
	bool freshly_connected = true; ///< Set on each connection until the connect hooks have run.
};

/// @brief One MIDI device: DIN, one of the Deluge's upstream USB ports, or one port of a hosted USB device.
class Device {
public:
	[[nodiscard]] static Device din(bool thru) {
		Device device{DeviceKind::Din, thru};
		return device;
	}
	/// @brief The computer's port @p port: port @p port of @p computer (its index the port's cable).
	[[nodiscard]] static Device upstream(const Endpoint& computer, UpstreamPort port, bool thru) {
		Device device{DeviceKind::UsbUpstream, thru};
		device.upstream_port_ = port;
		device.endpoint_ = &computer;
		device.port_ = static_cast<uint8_t>(port);
		if (port == UpstreamPort::Mpe) {
			for (const Direction direction : {Direction::In, Direction::Out}) {
				(void)device.group_.set_zones(direction, 7, 8);
			}
		}
		device.settings_.receive_clock = port == UpstreamPort::Midi;
		return device;
	}
	/// @brief Port @p port of @p endpoint. Named by the endpoint once it knows its ports (`refresh_port_names`).
	[[nodiscard]] static Device hosted(const Endpoint& endpoint, uint8_t port, bool thru) {
		Device device{DeviceKind::UsbDownstream, thru};
		device.endpoint_ = &endpoint;
		device.port_ = port;
		// A port made after its device's settings were read (a port-less entry) starts from them
		if (const std::optional<PortSeed>& seed = endpoint.seed()) {
			device.settings_ = seed->settings;
			(void)device.group_.set_zones(Direction::In, seed->in.lower_last_member(), seed->in.upper_last_member());
			(void)device.group_.set_zones(Direction::Out, seed->out.lower_last_member(), seed->out.upper_last_member());
		}
		device.refresh_name();
		return device;
	}

	[[nodiscard]] constexpr DeviceKind kind() const { return kind_; }
	[[nodiscard]] constexpr UpstreamPort upstream_port() const { return upstream_port_; }
	/// @brief A hosted device's name as shown (its endpoint's name for a one-port endpoint, else per port).
	[[nodiscard]] const std::string& name() const { return name_; }
	/// @brief The endpoint (the computer's, or a hosted device's) and which of its ports this is (0-based, the cable);
	/// null for DIN.
	[[nodiscard]] constexpr const Endpoint* endpoint() const { return endpoint_; }
	[[nodiscard]] constexpr uint8_t port() const { return port_; }
	[[nodiscard]] uint16_t vendor_id() const { return endpoint_ != nullptr ? endpoint_->vendor_id() : 0; }
	[[nodiscard]] uint16_t product_id() const { return endpoint_ != nullptr ? endpoint_->product_id() : 0; }
	/// @brief What the Deluge sends to this device and takes from it: its endpoint's policy for its port; the default
	/// (everything both ways) for a device with no endpoint (DIN).
	[[nodiscard]] constexpr PortPolicy policy() const {
		return endpoint_ != nullptr ? endpoint_->policy(port_) : PortPolicy{};
	}
	/// @brief Takes the name a hosted endpoint gives its port now (the computer's ports keep their own).
	void refresh_name() {
		if (endpoint_ != nullptr && endpoint_->kind() == EndpointKind::UsbDownstream) {
			name_ = endpoint_->port_display_name(port_);
		}
	}

	/// @brief The device's protocol state (one group while a device is one group).
	[[nodiscard]] constexpr GroupProtocol& group() { return group_; }
	[[nodiscard]] constexpr const GroupProtocol& group() const { return group_; }

	[[nodiscard]] constexpr DeviceSettings& settings() { return settings_; }
	[[nodiscard]] constexpr const DeviceSettings& settings() const { return settings_; }
	[[nodiscard]] constexpr Routes& routes() { return routes_; }
	[[nodiscard]] constexpr const Routes& routes() const { return routes_; }
	[[nodiscard]] constexpr Connection& connection() { return connection_; }
	[[nodiscard]] constexpr const Connection& connection() const { return connection_; }

private:
	Device(DeviceKind kind, bool thru) : kind_{kind} {
		settings_.thru = thru;
		if (kind == DeviceKind::Din) {
			connection_.slots = 1;
		}
	}

	DeviceSettings settings_;
	Routes routes_;
	Connection connection_;

	DeviceKind kind_;
	UpstreamPort upstream_port_ = UpstreamPort::Midi;
	std::string name_;
	const Endpoint* endpoint_ = nullptr;
	uint8_t port_ = 0;
	GroupProtocol group_;
};

/// @brief Renames each of @p endpoint's port devices: a port added or a jack name changed renames its siblings too.
inline void refresh_port_names(const Endpoint& endpoint) {
	for (Device* device : endpoint.ports()) {
		if (device != nullptr) {
			device->refresh_name();
		}
	}
}

/// @brief Whether @p a and @p b are ports of one endpoint (the computer's, or one hosted device's).
[[nodiscard]] constexpr bool same_endpoint(const Device& a, const Device& b) {
	return a.endpoint() != nullptr && a.endpoint() == b.endpoint();
}

/// @brief Whether a binding to @p bound hears input from @p from: any device when unbound, else @p bound itself,
/// or, with @p any_port, any port of @p bound's endpoint.
[[nodiscard]] constexpr bool matches_input(const Device* bound, bool any_port, const Device& from) {
	return bound == nullptr || bound == &from || (any_port && same_endpoint(*bound, from));
}

/// @brief Whether @p device wants @p message, sent for @p zone_filter's output zone or (none) for a channel.
/// A system message goes to DIN always and to USB only with clock out on. A zone's message goes while that output zone
/// is on; a channel's goes outside both output zones' channels.
[[nodiscard]] constexpr bool wants_output(const Device& device, const Message& message,
                                          std::optional<Zone> zone_filter) {
	if (message.is_system()) {
		return device.kind() == DeviceKind::Din || device.settings().send_clock;
	}
	const MpeZones& out = device.group().zones(Direction::Out);
	const uint8_t lower = out.lower_last_member();
	const uint8_t upper = out.upper_last_member();
	if (zone_filter) {
		return *zone_filter == Zone::Lower ? lower != 0 : upper != MpeZones::kChannels - 1;
	}
	return (lower == 0 || lower < message.channel) && (upper == MpeZones::kChannels - 1 || upper > message.channel);
}

/// @brief A received message's device, the group it arrived on, and (for a connection of its own, as a hosted unit's)
/// the route back to that connection, where its SysEx replies go. A connection's group is freed when it goes: a ref
/// kept past its message (a queued SysEx request) is re-aimed by MidiEngine::connection_gone.
class GroupRef {
public:
	constexpr GroupRef(Device& device, GroupProtocol& group, std::optional<Route> reply = std::nullopt)
	    : device_{&device}, group_{&group}, reply_{reply} {}
	[[nodiscard]] constexpr Device& device() const { return *device_; }
	[[nodiscard]] constexpr GroupProtocol& group() const { return *group_; }
	/// @brief Where a reply goes: the connection it arrived on, or (none) the device's first route.
	[[nodiscard]] constexpr std::optional<Route> reply_route() const { return reply_; }

private:
	Device* device_;
	GroupProtocol* group_;
	std::optional<Route> reply_;
};

/// @brief @p device and its group.
[[nodiscard]] inline GroupRef group_of(Device& device) {
	return GroupRef{device, device.group()};
}

} // namespace deluge::midi
