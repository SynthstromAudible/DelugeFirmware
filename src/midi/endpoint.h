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
/// @brief A hosted USB-MIDI endpoint (L4): what belongs to the whole USB device — its identity, its jack names and the
///        Deluge's policy towards it — and its ports, each a `Device` of its own.

#include "midi/device_settings.h"
#include "midi/protocol/mpe_zones.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace deluge::midi {

class Device;

/// @brief The settings and zones a hosted device's ports start from: a saved entry that named no port (every entry
/// before ports were told apart) applies to every port, those made after it was read too.
struct PortSeed {
	DeviceSettings settings;
	MpeZones in;
	MpeZones out;
};

/// @brief Which connection an endpoint is: upstream, what the Deluge is plugged into over USB (a computer, a tablet);
/// or
///        downstream, a USB device plugged into the Deluge.
enum class EndpointKind : uint8_t { UsbUpstream, UsbDownstream };

/// @brief What the Deluge sends to a port: nothing (no music and no replies; only the SysEx the device's own driver
/// addresses to it, as a LUMI's configuration), its SysEx replies only, or everything (broadcasts, sends addressed to
/// the device, replies).
enum class Sends : uint8_t { Nothing, RepliesOnly, Everything };

/// @brief What the Deluge takes from a port: everything, or SysEx only (every other message dropped on arrival).
enum class Hears : uint8_t { Everything, SysexOnly };

/// @brief What the Deluge sends to one port of an endpoint and takes from it. Follows from the endpoint's kind, the
/// port's role and the device's identity; not saved.
struct PortPolicy {
	Sends sends = Sends::Everything;
	Hears hears = Hears::Everything;

	constexpr bool operator==(const PortPolicy&) const = default;
};

/// @brief One USB connection: the computer's, or a hosted device's — identity (name, then USB ids, as references find
/// a hosted one), jack names and each port's policy. Its ports are the `Device`s the app made for them, by port index;
/// a hosted endpoint known only from a file holds the ports references named.
class Endpoint {
public:
	/// @brief The most ports an endpoint has: USB-MIDI 1.0's cables.
	static constexpr size_t kMaxPorts = 16;

	Endpoint(EndpointKind kind, std::string name, uint16_t vendor_id, uint16_t product_id)
	    : kind_{kind}, name_{std::move(name)}, vendor_id_{vendor_id}, product_id_{product_id} {}

	[[nodiscard]] constexpr EndpointKind kind() const { return kind_; }

	[[nodiscard]] const std::string& name() const { return name_; }
	[[nodiscard]] constexpr uint16_t vendor_id() const { return vendor_id_; }
	[[nodiscard]] constexpr uint16_t product_id() const { return product_id_; }
	/// @brief The endpoint takes the name and USB ids it is seen with.
	void set_identity(std::string name, uint16_t vendor_id, uint16_t product_id) {
		name_ = std::move(name);
		vendor_id_ = vendor_id;
		product_id_ = product_id;
	}

	/// @brief Its ports' devices by index; null where none was made.
	[[nodiscard]] std::span<Device* const> ports() const { return ports_; }
	void set_port(uint8_t port, Device* device) {
		if (port < kMaxPorts) {
			ports_[port] = device;
		}
	}
	/// @brief How many ports it is known to have: past the last made, or as many as it named jacks for.
	[[nodiscard]] size_t port_count() const {
		const auto made = std::ranges::find_last_if(ports_, [](const Device* d) { return d != nullptr; });
		const size_t ports = made.empty() ? 0 : static_cast<size_t>(made.begin() - ports_.begin()) + 1;
		return std::max(ports, jack_count_);
	}

	/// @brief The USB descriptor's jack names, one per cable (empty where it gave none).
	void set_jack_names(std::span<const std::string_view> names) {
		jack_count_ = std::min(names.size(), kMaxPorts);
		for (size_t port = 0; port < kMaxPorts; port++) {
			jacks_[port] = port < jack_count_ ? std::string{names[port]} : std::string{};
		}
	}

	/// @brief What @p port is called: one port, the endpoint's name; several, its jack name when the device named
	/// every jack, each distinct and non-empty (with the endpoint's name before one that does not start with it), else
	/// the endpoint's name and the port's 1-based number. A port past the device's jacks (named by a saved reference
	/// only) is numbered, and leaves the others their jack names.
	[[nodiscard]] std::string port_display_name(uint8_t port) const {
		const size_t count = std::max<size_t>(port_count(), 1);
		if (count == 1) {
			return name_;
		}
		if (port < jack_count_ && jacks_named(jack_count_)) {
			const std::string& jack = jacks_[port];
			return starts_with_name(jack) ? jack : joined(jack);
		}
		return joined(std::to_string(port + 1));
	}

	/// @brief What the Deluge sends to @p port and takes from it (the default past the last port).
	[[nodiscard]] constexpr PortPolicy policy(uint8_t port) const {
		return port < kMaxPorts ? policies_[port] : PortPolicy{};
	}
	constexpr void set_policy(uint8_t port, PortPolicy policy) {
		if (port < kMaxPorts) {
			policies_[port] = policy;
		}
	}
	/// @brief @p policy for every port.
	constexpr void set_policies(PortPolicy policy) { policies_.fill(policy); }

	/// @brief Whether a reference to one of its ports must name the port: it has (or a saved reference said it has)
	/// more than one.
	[[nodiscard]] bool multi_port() const { return multi_port_ || port_count() > 1; }
	/// @brief Records that a saved reference named one of its ports, so it is several-port while unplugged too.
	constexpr void set_multi_port() { multi_port_ = true; }

	/// @brief What a port made from now on starts from, if a port-less entry was read.
	[[nodiscard]] const std::optional<PortSeed>& seed() const { return seed_; }
	void set_seed(const PortSeed& seed) { seed_ = seed; }

private:
	/// The endpoint's name, then @p suffix; @p suffix alone for an endpoint with no name.
	[[nodiscard]] std::string joined(const std::string& suffix) const {
		return name_.empty() ? suffix : name_ + " " + suffix;
	}

	[[nodiscard]] bool jacks_named(size_t count) const {
		if (jack_count_ < count) {
			return false;
		}
		const std::span named{jacks_.data(), count};
		for (size_t i = 0; i < count; i++) {
			if (named[i].empty() || std::ranges::count(named, named[i]) > 1) {
				return false;
			}
		}
		return true;
	}
	[[nodiscard]] bool starts_with_name(std::string_view jack) const {
		return jack.size() >= name_.size()
		       && std::ranges::equal(jack.substr(0, name_.size()), name_, [](char a, char b) {
			          return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
		          });
	}

	EndpointKind kind_;
	std::string name_;
	uint16_t vendor_id_;
	uint16_t product_id_;
	std::array<Device*, kMaxPorts> ports_{};
	std::array<std::string, kMaxPorts> jacks_{};
	size_t jack_count_ = 0;
	std::array<PortPolicy, kMaxPorts> policies_{};
	bool multi_port_ = false;
	std::optional<PortSeed> seed_;
};

} // namespace deluge::midi
