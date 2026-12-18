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

export module deluge.midi.protocol:mpe_zones;
import std.compat;

export namespace deluge::midi {

/// @brief An MPE zone: Lower has its master on channel 0 and members counting up; Upper its master on 15, counting
/// down.
enum class Zone : uint8_t { Lower, Upper };

/// @brief A port's two MPE zones, held as the last member channel of each (the lower zone off at 0, the upper at 15),
/// with the rules that read and change them.
class MpeZones {
public:
	static constexpr uint8_t kLowerOff = 0;
	static constexpr uint8_t kUpperOff = 15;
	static constexpr uint8_t kChannels = 16;

	MpeZones() = default;

	/// @brief The zones exactly as given, neither moved out of the other's way: a menu's settings or a saved file's
	/// values, which hold both at once. Where they overlap, a channel reads as the lower zone's.
	[[nodiscard]] static constexpr MpeZones with_last_members(uint8_t lower_last, uint8_t upper_last) {
		MpeZones zones;
		zones.lower_last_ = lower_last;
		zones.upper_last_ = upper_last;
		return zones;
	}

	[[nodiscard]] constexpr uint8_t lower_last_member() const { return lower_last_; }
	[[nodiscard]] constexpr uint8_t upper_last_member() const { return upper_last_; }

	[[nodiscard]] constexpr bool is_on(Zone zone) const {
		return zone == Zone::Lower ? lower_last_ != kLowerOff : upper_last_ != kUpperOff;
	}
	/// @brief The zone's member channels, its master not counted.
	[[nodiscard]] constexpr uint8_t members(Zone zone) const {
		return zone == Zone::Lower ? lower_last_ : static_cast<uint8_t>(kUpperOff - upper_last_);
	}

	/// @brief The zone @p channel belongs to (as master or member), if any. The lower zone is checked first.
	[[nodiscard]] constexpr std::optional<Zone> zone_of(uint8_t channel) const {
		if (lower_last_ != kLowerOff && lower_last_ >= channel) {
			return Zone::Lower;
		}
		if (upper_last_ != kUpperOff && upper_last_ <= channel) {
			return Zone::Upper;
		}
		return std::nullopt;
	}
	[[nodiscard]] constexpr bool is_in_a_zone(uint8_t channel) const { return zone_of(channel).has_value(); }
	/// @brief Whether @p channel is a zone's member channel: 1 to 14, in a zone, never a master.
	[[nodiscard]] constexpr bool is_member(uint8_t channel) const {
		return channel >= 1 && channel <= 14 && is_in_a_zone(channel);
	}
	[[nodiscard]] constexpr bool is_master(uint8_t channel) const {
		return (lower_last_ != kLowerOff && channel == 0) || (upper_last_ != kUpperOff && channel == 15);
	}

	/// @brief Sets @p zone to @p members member channels (0 turns it off) and moves the other zone out of its way, as
	/// the MPE specification says. Returns the channels whose zone changed (joined, left, or moved between zones).
	constexpr uint16_t set(Zone zone, uint8_t members) {
		const MpeZones before = *this;
		if (zone == Zone::Lower) {
			lower_last_ = members;
			move_upper_out_of_the_way();
		}
		else {
			upper_last_ = static_cast<uint8_t>(kUpperOff - members);
			move_lower_out_of_the_way();
		}
		return before.moved_to(*this);
	}

	/// @brief Sets @p zone to @p members member channels and moves that zone, not the other, out of the other's way:
	/// a saved file read after the user or an MCM set the other zone yields to it. Returns the moved channels.
	constexpr uint16_t set_yielding(Zone zone, uint8_t members) {
		const MpeZones before = *this;
		if (zone == Zone::Lower) {
			lower_last_ = members;
			move_lower_out_of_the_way();
		}
		else {
			upper_last_ = static_cast<uint8_t>(kUpperOff - members);
			move_upper_out_of_the_way();
		}
		return before.moved_to(*this);
	}

	/// @brief The channels whose zone differs between this and @p after.
	[[nodiscard]] constexpr uint16_t moved_to(const MpeZones& after) const {
		uint16_t moved = 0;
		for (uint8_t c = 0; c < kChannels; c++) {
			if (zone_of(c) != after.zone_of(c)) {
				moved |= static_cast<uint16_t>(1u << c);
			}
		}
		return moved;
	}

	friend constexpr bool operator==(const MpeZones&, const MpeZones&) = default;

private:
	constexpr void move_upper_out_of_the_way() {
		if (lower_last_ >= 14) {
			upper_last_ = kUpperOff;
		}
		else if (lower_last_ >= 1 && upper_last_ <= lower_last_) {
			upper_last_ = static_cast<uint8_t>(lower_last_ + 1);
		}
	}
	constexpr void move_lower_out_of_the_way() {
		if (upper_last_ <= 1) {
			lower_last_ = kLowerOff;
		}
		else if (upper_last_ <= 14 && lower_last_ >= upper_last_) {
			lower_last_ = static_cast<uint8_t>(upper_last_ - 1);
		}
	}

	uint8_t lower_last_ = kLowerOff;
	uint8_t upper_last_ = kUpperOff;
};

} // namespace deluge::midi
