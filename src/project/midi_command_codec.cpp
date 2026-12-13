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

#include "project/midi_command_codec.h"

#include "serialization/tree.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

namespace deluge::project {

using serialization::text_of;
using serialization::Value;

namespace {

/// The text a hex attribute holds: `0x` and @p digits upper-case digits.
Value hex_text(uint32_t value, int digits) {
	char text[11];
	std::snprintf(text, sizeof text, "0x%0*X", digits, value);
	return Value::makeScalar(text);
}

/// The legacy `port` word of each of the Deluge's USB ports, from port 1.
constexpr std::array<std::string_view, kNumUpstreamPorts> kUpstreamWords{"upstreamUSB", "upstreamUSB2", "upstreamUSB3"};

} // namespace

Value encode_device(const MidiDeviceRef& device) {
	auto map = Value::makeMap();
	std::visit(
	    [&map](const auto& kind) {
		    using Kind = std::decay_t<decltype(kind)>;
		    if constexpr (std::is_same_v<Kind, MidiDin>) {
			    map.set("port", Value::makeScalar("din"));
		    }
		    else if constexpr (std::is_same_v<Kind, MidiUsbUpstream>) {
			    const size_t index = std::clamp<size_t>(kind.port, 1, kNumUpstreamPorts) - 1;
			    map.set("port", Value::makeScalar(std::string{kUpstreamWords[index]}));
		    }
		    else {
			    map.set("name", Value::makeScalar(kind.name));
			    map.set("vendorId", hex_text(kind.vendor_id, 4));
			    map.set("productId", hex_text(kind.product_id, 4));
			    if (kind.port) {
				    map.set("hostPort", Value::makeNumber(*kind.port));
			    }
		    }
	    },
	    device);
	return map;
}

std::optional<MidiDeviceRef> decode_device(const Value& node) {
	if (!node.isMap()) {
		return std::nullopt;
	}
	if (const std::string* port = text_of(node.find("port"))) {
		for (size_t i = 0; i < kUpstreamWords.size(); ++i) {
			if (*port == kUpstreamWords[i]) {
				return MidiUsbUpstream{.port = static_cast<uint8_t>(i + 1)};
			}
		}
		if (*port == "din") {
			return MidiDin{};
		}
	}
	MidiUsbDownstream downstream;
	if (const std::string* name = text_of(node.find("name"))) {
		downstream.name = *name;
	}
	downstream.vendor_id = static_cast<uint16_t>(serialization::hex_of(node.find("vendorId")).value_or(0));
	downstream.product_id = static_cast<uint16_t>(serialization::hex_of(node.find("productId")).value_or(0));
	if (const std::optional<int32_t> number = serialization::int_of(node.find("hostPort"));
	    number && *number >= 1 && *number <= kMaxHostPort) {
		downstream.port = static_cast<uint8_t>(*number);
	}
	if (!downstream.name.empty() || downstream.vendor_id != 0) {
		return downstream;
	}
	return std::nullopt;
}

} // namespace deluge::project
