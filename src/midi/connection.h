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

#include "midi/device.h"
#include "midi/endpoint.h"
#include "midi/protocol/group_protocol.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::midi {

/// @brief One live link to an endpoint: DIN, the computer on one USB controller, or one plugged-in unit. It carries the
/// endpoint's ports on its cables, each with the live protocol state of this link alone; two identical units share
/// their ports' devices, never this. (MIDI-CI state, per unit, belongs here too.) It owns nothing: whoever attaches the
/// groups makes them, and frees them after detaching.
class Connection {
public:
	/// @brief The most cables (USB-MIDI 1.0 jacks, or UMP groups) a link carries.
	static constexpr uint8_t kMaxCables = 16;

	/// @brief One cable: the port's device, its live group, and whether output may go on it. All zeros when empty, so
	/// a connection with nothing attached can sit in memory the boot zeroes.
	struct Cable {
		Device* device = nullptr;
		GroupProtocol* group = nullptr;
		bool may_send = false;
	};

	/// @brief A link on the boundary port @p port, with nothing attached.
	constexpr explicit Connection(uint8_t port = 0) : port_{port} {}

	/// @brief The boundary port the link's bytes go over.
	[[nodiscard]] constexpr uint8_t port() const { return port_; }
	/// @brief Moves the link to boundary port @p port.
	constexpr void set_port(uint8_t port) { port_ = port; }

	/// @brief The endpoint attached, or null while nothing is.
	[[nodiscard]] constexpr const Endpoint* endpoint() const { return endpoint_; }

	/// @brief Attaches @p endpoint with @p cables, from cable 0; those past kMaxCables are left out.
	constexpr void attach(const Endpoint& endpoint, std::span<const Cable> cables) {
		detach();
		endpoint_ = &endpoint;
		count_ = static_cast<uint8_t>(std::min<size_t>(cables.size(), kMaxCables));
		std::copy_n(cables.begin(), count_, cables_.begin());
	}

	/// @brief Detaches the endpoint and every cable.
	constexpr void detach() {
		endpoint_ = nullptr;
		cables_ = {};
		count_ = 0;
	}

	/// @brief How many cables are attached.
	[[nodiscard]] constexpr uint8_t cable_count() const { return count_; }

	/// @brief Cable @p index, or null past the cables attached or where the cable has no device.
	[[nodiscard]] constexpr const Cable* cable(uint8_t index) const {
		if (index >= count_ || cables_[index].device == nullptr) {
			return nullptr;
		}
		return &cables_[index];
	}

	/// @brief Cable @p index's device, its live group and the route its SysEx replies take, or none for a cable without
	/// a group. A reply goes back on the cable it came on; from a cable the Deluge may not send on, on cable 0 of this
	/// link if it may send there; else nowhere (a route that may not send).
	[[nodiscard]] constexpr std::optional<GroupRef> ref(uint8_t index) const {
		const Cable* found = cable(index);
		if (found == nullptr || found->group == nullptr) {
			return std::nullopt;
		}
		return GroupRef{*found->device, *found->group, reply_route(index)};
	}

private:
	[[nodiscard]] constexpr Route reply_route(uint8_t index) const {
		if (cables_[index].may_send) {
			return Route{.port = port_, .group = index, .may_send = true};
		}
		if (const Cable* first = cable(0); first != nullptr && first->may_send) {
			return Route{.port = port_, .group = 0, .may_send = true};
		}
		return Route{.port = port_, .group = index, .may_send = false};
	}

	std::array<Cable, kMaxCables> cables_{};
	const Endpoint* endpoint_ = nullptr;
	uint8_t port_;
	uint8_t count_ = 0;
};

} // namespace deluge::midi
