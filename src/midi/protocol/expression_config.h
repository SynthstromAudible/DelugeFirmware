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

#include "midi/message.h"
#include "midi/protocol/expression_input.h"
#include "midi/protocol/mpe_zones.h"
#include "midi/protocol/rpn.h"

#include <array>
#include <cstdint>
#include <utility>

namespace deluge::midi {

/// @brief Which way a group's MIDI goes: received by the Deluge, or sent by it.
enum class Direction : uint8_t { In, Out };

/// @brief A port's configured MPE zones and pitch bend ranges, both directions: what is saved, what a menu edits, and
/// what each of the port's live groups starts from.
class ExpressionConfig {
public:
	/// @brief Both directions' zones as the Deluge's upstream MPE port has them by default: lower zone to channel 7,
	/// upper zone from channel 8.
	[[nodiscard]] static constexpr ExpressionConfig mpe_port() {
		constexpr uint8_t kLowerLast = 7;
		constexpr uint8_t kUpperLast = 8;
		ExpressionConfig config;
		for (const Direction direction : {Direction::In, Direction::Out}) {
			(void)config.set_zones(direction, kLowerLast, kUpperLast);
		}
		return config;
	}

	/// @brief @p direction's zones and bend ranges.
	[[nodiscard]] constexpr const ExpressionInput& expression(Direction direction) const {
		return expression_[std::to_underlying(direction)];
	}
	/// @copydoc expression(Direction) const
	[[nodiscard]] constexpr ExpressionInput& expression(Direction direction) {
		return expression_[std::to_underlying(direction)];
	}
	/// @brief @p direction's zones.
	[[nodiscard]] constexpr const MpeZones& zones(Direction direction) const { return expression(direction).zones(); }

	/// @brief Sets @p direction's zones as given, neither moved out of the other's way (a menu's settings).
	/// @return What changed, the channels that moved zone included.
	constexpr Effects set_zones(Direction direction, uint8_t lower_last, uint8_t upper_last) {
		return expression(direction).set_zones(MpeZones::with_last_members(lower_last, upper_last));
	}

	/// @brief Sends to @p send (`void(const Message&)`) the MPE configuration messages announcing each output zone that
	/// is on, lower first.
	template <class Send>
	constexpr void announce_output_zones(Send send) const {
		constexpr uint8_t kLowerMaster = 0;
		constexpr uint8_t kUpperMaster = MpeZones::kChannels - 1;
		const MpeZones& out = zones(Direction::Out);
		if (out.lower_last_member() != kLowerMaster) {
			for (const Message& message : rpn_messages(kLowerMaster, kRpnMpeConfiguration, out.lower_last_member())) {
				send(message);
			}
		}
		if (out.upper_last_member() != kUpperMaster) {
			for (const Message& message : rpn_messages(kUpperMaster, kRpnMpeConfiguration,
			                                           static_cast<uint8_t>(kUpperMaster - out.upper_last_member()))) {
				send(message);
			}
		}
	}

private:
	std::array<ExpressionInput, 2> expression_{};
};

} // namespace deluge::midi
