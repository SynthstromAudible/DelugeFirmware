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
/// @brief The live group a spec's received MIDI arrives on. DIN's and the computer's are the app's own; a plugged-in
///        hosted unit's is its connection's; a hosted device a spec made and never connected gets a spare of the spec's
///        own, started from the device's configuration and kept until the device goes (`forget_spare`).

#include "io/midi/midi_device_manager.h"
#include "midi/connection.h"
#include "midi/device.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/group_protocol.h"

#include <cstdint>
#include <map>

namespace deluge::test {

namespace detail {
/// @brief The spare groups, by device.
inline std::map<const ::deluge::midi::Device*, ::deluge::midi::GroupProtocol>& spares() {
	static std::map<const ::deluge::midi::Device*, ::deluge::midi::GroupProtocol> groups;
	return groups;
}
} // namespace detail

/// @brief @p device's live group, as a message from it arrives on: its first connected one, else a spare.
inline ::deluge::midi::GroupProtocol& live_group(::deluge::midi::Device& device) {
	::deluge::midi::GroupProtocol* first = nullptr;
	if (device.kind() == ::deluge::midi::DeviceKind::UsbUpstream) {
		first = &MIDIDeviceManager::computerGroup(0, device.upstream_port());
	}
	else {
		MIDIDeviceManager::forEachConnectedGroup(device, [&](::deluge::midi::GroupProtocol& group) {
			if (first == nullptr) {
				first = &group;
			}
		});
	}
	if (first != nullptr) {
		return *first;
	}
	auto [found, made] = detail::spares().try_emplace(&device);
	if (made) {
		(void)found->second.configure(device.expression_config());
	}
	return found->second;
}

/// @brief A message from @p device: the device and its live group, replies to its first route.
inline ::deluge::midi::GroupRef group_of(::deluge::midi::Device& device) {
	return ::deluge::midi::GroupRef{device, live_group(device)};
}

/// @brief Sets @p device's zones as a menu does: its configuration and every live group, a spare included.
inline void set_zones(::deluge::midi::Device& device, ::deluge::midi::Direction direction, uint8_t lower_last,
                      uint8_t upper_last) {
	(void)device.expression_config().set_zones(direction, lower_last, upper_last);
	MIDIDeviceManager::forEachConnectedGroup(device, [&](::deluge::midi::GroupProtocol& group) {
		(void)group.set_zones(direction, lower_last, upper_last);
	});
	if (const auto found = detail::spares().find(&device); found != detail::spares().end()) {
		(void)found->second.set_zones(direction, lower_last, upper_last);
	}
}

/// @brief Copies @p device's configuration (both directions' zones and bend ranges) into every live group a spec may
/// hand out for it, after a spec edited the configuration in place.
inline void sync_live(::deluge::midi::Device& device) {
	const auto copy = [&](::deluge::midi::GroupProtocol& group) {
		for (const ::deluge::midi::Direction direction :
		     {::deluge::midi::Direction::In, ::deluge::midi::Direction::Out}) {
			group.expression(direction) = device.expression_config().expression(direction);
		}
	};
	MIDIDeviceManager::forEachConnectedGroup(device, copy);
	if (const auto found = detail::spares().find(&device); found != detail::spares().end()) {
		copy(found->second);
	}
}

/// @brief Cable @p cable's device on @p connection, or null where none is connected.
inline ::deluge::midi::Device* cable_device(const ::deluge::midi::Connection& connection, uint8_t cable) {
	const ::deluge::midi::Connection::Cable* found = connection.cable(cable);
	return found != nullptr ? found->device : nullptr;
}

/// @brief Cable @p cable's live group on @p connection, or null where none is.
inline ::deluge::midi::GroupProtocol* cable_group(const ::deluge::midi::Connection& connection, uint8_t cable) {
	const ::deluge::midi::Connection::Cable* found = connection.cable(cable);
	return found != nullptr ? found->group : nullptr;
}

/// @brief Drops @p device's spare group: the device is going, and another may take its address.
inline void forget_spare(const ::deluge::midi::Device& device) {
	detail::spares().erase(&device);
}

/// @brief Drops every spare group: a spec that forgets the hosted devices (`hostedEndpoints.clear()`) calls it, so a
/// device made later at a freed one's address starts from its own configuration, not the old one's state.
inline void forget_spares() {
	detail::spares().clear();
}

} // namespace deluge::test
