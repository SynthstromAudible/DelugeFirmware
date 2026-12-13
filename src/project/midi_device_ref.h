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
/// @brief Which MIDI device something names: a song's learned command, a settings file's device. One form wherever a
///        device is named, on disk and in the model.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace deluge::project {

/// The most ports a USB device plugged into the Deluge has (USB-MIDI's 16 cables).
inline constexpr uint8_t kMaxHostPort = 16;
/// The Deluge's own USB-MIDI ports, as the host it is plugged into sees them: MIDI, MPE, SysEx.
inline constexpr uint8_t kNumUpstreamPorts = 3;

/// @brief The DIN MIDI ports.
struct MidiDin {
	bool operator==(const MidiDin&) const = default;
};

/// @brief Upstream: a port of what the Deluge is plugged into over USB (a computer, a tablet, a hosting synth).
struct MidiUsbUpstream {
	uint8_t port{1}; ///< 1 to kNumUpstreamPorts
	bool operator==(const MidiUsbUpstream&) const = default;
};

/// @brief Downstream: a USB device plugged into the Deluge, known by its product name and USB ids.
struct MidiUsbDownstream {
	std::string name;
	uint16_t vendor_id{0};
	uint16_t product_id{0};
	/// The device's port, numbered from 1; none for any port of it (a reference that never named one).
	std::optional<uint8_t> port;
	bool operator==(const MidiUsbDownstream&) const = default;
};

/// @brief A MIDI device: which end of which connection.
using MidiDeviceRef = std::variant<MidiDin, MidiUsbUpstream, MidiUsbDownstream>;

/// @brief The kinds of MidiDeviceRef, in its order.
enum class MidiDeviceKind : uint8_t { Din, UsbUpstream, UsbDownstream };
static_assert(std::variant_size_v<MidiDeviceRef> == std::to_underlying(MidiDeviceKind::UsbDownstream) + 1);
static_assert(
    std::is_same_v<std::variant_alternative_t<std::to_underlying(MidiDeviceKind::Din), MidiDeviceRef>, MidiDin>);
static_assert(std::is_same_v<std::variant_alternative_t<std::to_underlying(MidiDeviceKind::UsbUpstream), MidiDeviceRef>,
                             MidiUsbUpstream>);
static_assert(
    std::is_same_v<std::variant_alternative_t<std::to_underlying(MidiDeviceKind::UsbDownstream), MidiDeviceRef>,
                   MidiUsbDownstream>);

/// @brief The kind of @p device.
[[nodiscard]] constexpr MidiDeviceKind kind_of(const MidiDeviceRef& device) {
	return static_cast<MidiDeviceKind>(device.index());
}

/// @brief Which of the Deluge's own USB ports @p upstream is, from 0; a number outside 1 to kNumUpstreamPorts at the
///        nearer end, so every reader and writer of it agrees.
[[nodiscard]] constexpr std::size_t upstream_index(const MidiUsbUpstream& upstream) {
	return std::clamp<std::size_t>(upstream.port, 1, kNumUpstreamPorts) - 1;
}

/// The legacy files' words for the Deluge's own USB ports, by upstream_index.
inline constexpr std::array<std::string_view, kNumUpstreamPorts> kUpstreamPortWords{"upstreamUSB", "upstreamUSB2",
                                                                                    "upstreamUSB3"};

/// @brief Whether @p device means any port of a downstream USB device.
[[nodiscard]] constexpr bool any_port_of(const MidiDeviceRef& device) {
	const auto* downstream = std::get_if<MidiUsbDownstream>(&device);
	return downstream != nullptr && !downstream->port;
}

} // namespace deluge::project
