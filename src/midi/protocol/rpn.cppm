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

export module deluge.midi.protocol:rpn;
import std.compat;

import deluge.midi.wire;

export namespace deluge::midi {

/// @brief Pitch bend sensitivity: the data entry's MSB is the range in semitones.
inline constexpr uint16_t kRpnPitchBendSensitivity = 0;
/// @brief MPE Configuration Message: on a zone's master channel, the data entry's MSB is the zone's member count.
inline constexpr uint16_t kRpnMpeConfiguration = 6;

/// @brief One registered parameter's value, whatever carried it: today a MIDI 1.0 data entry; later a MIDI 2.0
/// Registered Controller, whose value is 32 bits.
struct Rpn {
	uint8_t channel;
	/// @brief The 14-bit parameter number: the select MSB (CC 101) times 128 plus the select LSB (CC 100).
	uint16_t number;
	/// @brief The value on the MIDI 2.0 32-bit scale.
	uint32_t value;

	/// @brief The value's top 7 bits: the MIDI 1.0 data entry MSB it was, or would be.
	[[nodiscard]] constexpr uint8_t msb() const { return static_cast<uint8_t>(value >> 25); }

	/// @brief A data entry MSB (CC 6, LSB 0) scaled up as the MIDI 2.0 specification's Min-Center-Max upscaling
	/// scales 14 bits to 32: minimum, centre (MSB 64) and maximum land on 0, 0x80000000 and the top.
	[[nodiscard]] static constexpr Rpn from_msb(uint8_t channel, uint16_t number, uint8_t msb) {
		constexpr uint32_t kSourceBits = 14;
		constexpr uint32_t kShift = 32 - kSourceBits;
		constexpr uint32_t kRepeatBits = kSourceBits - 1;
		const uint32_t source = static_cast<uint32_t>(msb & 0x7F) << 7;
		uint32_t value = source << kShift;
		if (source > (1u << kRepeatBits)) {
			// Above the centre the source's low bits repeat down through the new low bits, so the maximum reaches
			// the top of the range.
			static_assert(kShift > kRepeatBits);
			uint32_t repeat = (source & ((1u << kRepeatBits) - 1)) << (kShift - kRepeatBits);
			while (repeat != 0) {
				value |= repeat;
				repeat >>= kRepeatBits;
			}
		}
		return Rpn{.channel = channel, .number = number, .value = value};
	}
};

/// @brief Follows each channel's registered-parameter selection (CC 101, CC 100) and turns a data entry (CC 6) into
/// an Rpn. Today's rules: any other controller below 120 clears the selection; channel mode messages (120–127) and
/// non-controller messages leave it.
class RpnTracker {
public:
	[[nodiscard]] constexpr std::optional<Rpn> feed(const Message& message) {
		if (message.kind != Kind::ControlChange || message.channel >= kChannels) {
			return std::nullopt;
		}
		Selection& selected = selection_[message.channel];
		switch (message.data1) {
		case kSelectMsb:
			selected.msb = message.data2;
			return std::nullopt;
		case kSelectLsb:
			selected.lsb = message.data2;
			return std::nullopt;
		case kDataEntryMsb:
			if (!selected.is_set()) {
				return std::nullopt;
			}
			return Rpn::from_msb(message.channel, static_cast<uint16_t>((selected.msb << 7) | selected.lsb),
			                     message.data2);
		default:
			if (message.data1 < kFirstChannelMode) {
				selected = Selection{};
			}
			return std::nullopt;
		}
	}

private:
	static constexpr uint8_t kChannels = 16;
	static constexpr uint8_t kDataEntryMsb = 6;
	static constexpr uint8_t kSelectLsb = 100;
	static constexpr uint8_t kSelectMsb = 101;
	static constexpr uint8_t kFirstChannelMode = 120;
	static constexpr uint8_t kNone = 0x7F;

	struct Selection {
		uint8_t msb = kNone;
		uint8_t lsb = kNone;
		/// @brief Today's rule: a parameter counts as selected unless both halves are the null value.
		[[nodiscard]] constexpr bool is_set() const { return msb != kNone || lsb != kNone; }
	};
	std::array<Selection, kChannels> selection_{};
};

/// @brief The five controllers that send one registered parameter's value: select LSB and MSB, data entry MSB, then
/// the null parameter so a later data entry changes nothing.
[[nodiscard]] constexpr std::array<Message, 5> rpn_messages(uint8_t channel, uint16_t number, uint8_t msb) {
	return {Message::control_change(channel, 100, static_cast<uint8_t>(number & 0x7F)),
	        Message::control_change(channel, 101, static_cast<uint8_t>((number >> 7) & 0x7F)),
	        Message::control_change(channel, 6, msb), Message::control_change(channel, 100, 0x7F),
	        Message::control_change(channel, 101, 0x7F)};
}

} // namespace deluge::midi
