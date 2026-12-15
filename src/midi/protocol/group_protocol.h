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
#include "midi/protocol/expression_config.h"
#include "midi/protocol/expression_input.h"
#include "midi/protocol/held_notes.h"
#include "midi/protocol/mpe_zones.h"
#include "midi/protocol/rpn.h"
#include "midi/protocol/sysex_router.h"
#include "midi/sysex_reassembler.h"
#include "midi/ump.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <variant>

namespace deluge::midi {

/// @brief A SysEx message a group completed, and the request it carries.
struct ReceivedSysex {
	/// The message, framed by `F0` and `F7`, in the group's reassembly buffer until its next SysEx packet or
	/// `forget_sysex()`.
	std::span<uint8_t> message;
	SysexRequest request;
};

/// @brief One group's protocol state (one UMP group on one port: a USB-MIDI cable, or DIN) and the rules that run over
/// several parts of it at once. What a message does to the app stays the app's policy; this decides only what MIDI
/// itself says.
class GroupProtocol {
public:
	/// @brief Takes a SysEx packet; when it completes a message the Deluge answers or acts on, the message and its
	/// request. A Deluge command sets the ID this group's replies go under before it is returned.
	[[nodiscard]] std::optional<ReceivedSysex> receive_sysex(const Ump& packet) {
		const std::optional<std::span<uint8_t>> message = sysex_in_.push(packet);
		if (!message) {
			return std::nullopt;
		}
		const std::optional<SysexRequest> request = route_sysex(*message);
		if (!request) {
			return std::nullopt;
		}
		if (const auto* command = std::get_if<DelugeCommand>(&*request)) {
			reply_id_ = command->id;
		}
		return ReceivedSysex{.message = *message, .request = *request};
	}

	/// @brief @p message as this group sends it, under the ID its requests use.
	[[nodiscard]] constexpr SysexParts reply_header(std::span<const uint8_t> message) const {
		return midi::reply_header(reply_id_, message);
	}
	[[nodiscard]] constexpr SysexId reply_id() const { return reply_id_; }
	/// @brief Sets the ID replies go under, as a Deluge command under @p id would (tests; the device model).
	constexpr void set_reply_id(SysexId id) { reply_id_ = id; }
	/// @brief Drops a SysEx begun and never ended (the group went away mid-message).
	void forget_sysex() { sysex_in_.reset(); }

	/// @brief Tracks the notes @p message holds or releases.
	constexpr void note(const Message& message) { held_.feed(message); }
	[[nodiscard]] constexpr bool held(uint8_t channel, uint8_t note) const { return held_.held(channel, note); }
	/// @brief Forgets every held note (no note-off will come for them: a song swap, a detach).
	constexpr void forget_held() { held_ = {}; }

	/// The expression dimensions a channel's last values are kept for: pitch bend (X), CC74 (Y), pressure (Z).
	static constexpr size_t kExpressionDimensions = 3;
	/// @brief @p channel's last received expression values, as the app scales them to 16 bits; zero until received.
	[[nodiscard]] constexpr const std::array<int16_t, kExpressionDimensions>& expression_values(uint8_t channel) const {
		return expression_values_[channel];
	}
	constexpr void set_expression_value(uint8_t channel, size_t dimension, int16_t value) {
		expression_values_[channel][dimension] = value;
	}

	/// @brief Takes a control change; when it completes a registered parameter, applies it to the input and returns
	/// what that did. A change that moves channels between zones first hands each note held on them to @p release
	/// (`void(uint8_t channel, uint8_t note)`), channel by channel, while the old zones are still in force.
	template <class Release>
	[[nodiscard]] std::optional<Effects> control_change(const Message& message, Release release) {
		const std::optional<Rpn> rpn = rpn_.feed(message);
		if (!rpn) {
			return std::nullopt;
		}
		ExpressionInput& input = expression(Direction::In);
		const uint16_t moved = input.preview(*rpn).moved;
		for (uint8_t channel = 0; channel < HeldNotes::kChannels; channel++) {
			if ((moved >> channel & 1u) == 0) {
				continue;
			}
			held_.for_each(channel, [&](uint8_t note) { release(channel, note); });
			held_.clear(channel);
		}
		return input.apply(*rpn);
	}

	[[nodiscard]] constexpr const ExpressionInput& expression(Direction direction) const {
		return expression_[std::to_underlying(direction)];
	}
	[[nodiscard]] constexpr ExpressionInput& expression(Direction direction) {
		return expression_[std::to_underlying(direction)];
	}
	[[nodiscard]] constexpr const MpeZones& zones(Direction direction) const { return expression(direction).zones(); }
	/// @brief Starts both directions' zones and bend ranges from @p config (a connection's, or a configuration edit).
	/// @return The input direction's effects, the channels that moved zone included: their held notes are the caller's
	/// to release.
	constexpr Effects configure(const ExpressionConfig& config) {
		expression(Direction::Out) = config.expression(Direction::Out);
		ExpressionInput& in = expression(Direction::In);
		const MpeZones& wanted = config.zones(Direction::In);
		Effects effects = in.set_zones(wanted);
		in = config.expression(Direction::In);
		return effects;
	}

	/// @brief Both zones as given, neither moved out of the other's way (the menu's settings, a test's fixture).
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
	RpnTracker rpn_;
	HeldNotes held_;
	SysexReassembler sysex_in_;
	std::array<ExpressionInput, 2> expression_{};
	std::array<std::array<int16_t, kExpressionDimensions>, HeldNotes::kChannels> expression_values_{};
	SysexId reply_id_ = SysexId::Deluge;
};

} // namespace deluge::midi
