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

export module deluge.midi.device:endpoint;
import std.compat;

/// @file
/// @brief A hosted USB-MIDI endpoint (L4): what belongs to the whole USB device — its identity, its jack names and the
///        Deluge's policy towards it — and its ports, each a `Device` of its own.

export namespace deluge::midi {

class Device;

/// @brief Which connection an endpoint is: the DIN sockets; upstream, what the Deluge is plugged into over USB (a
///        computer, a tablet); or downstream, a USB device plugged into the Deluge.
enum class EndpointKind : uint8_t { Din, UsbUpstream, UsbDownstream };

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

/// @brief One MIDI endpoint: DIN, the computer, or a hosted device — identity (name, then USB ids, as references find
/// a hosted one), jack names and each port's policy. Its ports are the `Device`s the app made for them, by port index;
/// a hosted endpoint known only from a file holds the ports references named.
class Endpoint {
public:
	/// @brief The most ports an endpoint has: USB-MIDI 1.0's cables.
	static constexpr size_t kMaxPorts = 16;

	constexpr Endpoint(EndpointKind kind, std::string name, uint16_t vendor_id, uint16_t product_id)
	    : kind_{kind}, name_{std::move(name)}, vendor_id_{vendor_id}, product_id_{product_id} {}

	[[nodiscard]] constexpr EndpointKind kind() const { return kind_; }

	[[nodiscard]] constexpr const std::string& name() const { return name_; }
	[[nodiscard]] constexpr uint16_t vendor_id() const { return vendor_id_; }
	[[nodiscard]] constexpr uint16_t product_id() const { return product_id_; }
	/// @brief The endpoint takes the name and USB ids it is seen with.
	constexpr void set_identity(std::string name, uint16_t vendor_id, uint16_t product_id) {
		name_ = std::move(name);
		vendor_id_ = vendor_id;
		product_id_ = product_id;
	}

	/// @brief Its ports' devices by index; null where none was made.
	[[nodiscard]] constexpr std::span<Device* const> ports() const { return ports_; }
	constexpr void set_port(uint8_t port, Device* device) {
		if (port < kMaxPorts) {
			ports_[port] = device;
		}
	}
	/// @brief How many ports it is known to have: past the last made, or as many as it named jacks for.
	[[nodiscard]] size_t port_count() const;

	/// @brief The USB descriptor's jack names, one per cable (empty where it gave none).
	void set_jack_names(std::span<const std::string_view> names);

	/// @brief What @p port is called: one port, the endpoint's name; several, its jack name when the device named
	/// every jack, each distinct and non-empty (with the endpoint's name before one that does not start with it), else
	/// the endpoint's name and the port's 1-based number. A port past the device's jacks (named by a saved reference
	/// only) is numbered, and leaves the others their jack names.
	[[nodiscard]] std::string port_display_name(uint8_t port) const;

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
	[[nodiscard]] constexpr bool multi_port() const { return multi_port_ || port_count() > 1; }
	/// @brief Records that a saved reference named one of its ports, so it is several-port while unplugged too.
	constexpr void set_multi_port() { multi_port_ = true; }

private:
	/// The endpoint's name, then @p suffix; @p suffix alone for an endpoint with no name.
	[[nodiscard]] std::string joined(const std::string& suffix) const;
	/// Whether the first @p count jacks are each named, and distinctly.
	[[nodiscard]] bool jacks_named(size_t count) const;
	/// Whether @p jack starts with the endpoint's name, case ignored.
	[[nodiscard]] bool starts_with_name(std::string_view jack) const;

	EndpointKind kind_;
	std::string name_;
	uint16_t vendor_id_;
	uint16_t product_id_;
	std::array<Device*, kMaxPorts> ports_{};
	std::array<std::string, kMaxPorts> jacks_{};
	size_t jack_count_ = 0;
	std::array<PortPolicy, kMaxPorts> policies_{};
	bool multi_port_ = false;
};

} // namespace deluge::midi
