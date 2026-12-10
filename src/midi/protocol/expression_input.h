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

#include "midi/protocol/mpe_zones.h"
#include "midi/protocol/rpn.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace deluge::midi {

/// @brief Which of a zone's two pitch bend ranges: its master channel's (Main) or its member channels' (Member).
enum class BendRangeKind : uint8_t { Main, Member };

/// @brief One pitch bend range that changed: a zone's (zone set) or a channel's own (zone empty, channel set).
struct BendRangeChange {
	std::optional<Zone> zone;
	uint8_t channel;
	BendRangeKind kind;
	uint8_t semitones;
};

/// @brief The bend ranges one change reports: at most a zone's two.
class BendRangeChanges {
public:
	constexpr void push_back(const BendRangeChange& change) { changes_[size_++] = change; }
	[[nodiscard]] constexpr size_t size() const { return size_; }
	[[nodiscard]] constexpr const BendRangeChange& operator[](size_t i) const { return changes_[i]; }
	[[nodiscard]] constexpr const BendRangeChange* begin() const { return changes_.data(); }
	[[nodiscard]] constexpr const BendRangeChange* end() const { return changes_.data() + size_; }

private:
	std::array<BendRangeChange, 2> changes_{};
	size_t size_ = 0;
};

/// @brief What a change to an ExpressionInput did, for the app to act on.
struct Effects {
	/// @brief Each pitch bend range that changed.
	BendRangeChanges bend_ranges;
	/// @brief Whether an MPE configuration was accepted, whether or not it changed anything.
	bool configured = false;
	/// @brief Whether either zone moved.
	bool zones_changed = false;
	/// @brief The channels whose zone changed (bit n channel n): their held notes belong to another owner now.
	uint16_t moved = 0;
};

/// @brief One input port's MPE zones and pitch bend ranges, with every rule that reads or changes them.
class ExpressionInput {
public:
	static constexpr uint8_t kDefaultMainRange = 2;
	static constexpr uint8_t kDefaultMemberRange = 48;

	/// @brief The zones; they change only through apply(), set_zone(), set_zone_yielding() and set_zones().
	[[nodiscard]] constexpr const MpeZones& zones() const { return zones_; }

	[[nodiscard]] constexpr uint8_t zone_bend_range(Zone zone, BendRangeKind kind) const {
		return zone_ranges_[index(zone)][index(kind)];
	}
	/// @brief A channel's own range, 0 while none has been received.
	[[nodiscard]] constexpr uint8_t channel_bend_range(uint8_t channel) const { return channel_ranges_[channel]; }

	constexpr void set_zone_bend_range(Zone zone, BendRangeKind kind, uint8_t semitones) {
		zone_ranges_[index(zone)][index(kind)] = semitones;
	}
	constexpr void set_channel_bend_range(uint8_t channel, uint8_t semitones) { channel_ranges_[channel] = semitones; }

	/// @brief What applying @p rpn would do, changing nothing.
	[[nodiscard]] constexpr Effects preview(const Rpn& rpn) const {
		ExpressionInput copy = *this;
		return copy.apply(rpn);
	}

	/// @brief Applies a received registered parameter:
	/// - pitch bend sensitivity sets a zone's main range (on its master channel), its member range (on a member
	///   channel), or the channel's own range (outside any zone);
	/// - an MPE configuration on channel 0 or 15, under 16 members, sets that zone whatever its state (0 turns it off),
	///   moves the other zone out of the way and, when members > 0, resets the zone's ranges to 2 and 48;
	/// - any other parameter does nothing.
	constexpr Effects apply(const Rpn& rpn) {
		Effects effects;
		if (rpn.channel >= MpeZones::kChannels) {
			return effects;
		}
		const uint8_t msb = rpn.msb();
		if (rpn.number == kRpnPitchBendSensitivity) {
			const auto zone = zones_.zone_of(rpn.channel);
			if (zone) {
				const BendRangeKind kind = zones_.is_master(rpn.channel) ? BendRangeKind::Main : BendRangeKind::Member;
				set_zone_bend_range(*zone, kind, msb);
				effects.bend_ranges.push_back({.zone = zone, .channel = rpn.channel, .kind = kind, .semitones = msb});
			}
			else {
				set_channel_bend_range(rpn.channel, msb);
				effects.bend_ranges.push_back(
				    {.zone = std::nullopt, .channel = rpn.channel, .kind = BendRangeKind::Main, .semitones = msb});
			}
		}
		else if (rpn.number == kRpnMpeConfiguration && msb < MpeZones::kChannels
		         && (rpn.channel == 0 || rpn.channel == 15)) {
			const Zone zone = rpn.channel == 0 ? Zone::Lower : Zone::Upper;
			effects = set_zone(zone, msb);
			effects.configured = true;
			if (msb > 0) {
				for (const BendRangeKind kind : {BendRangeKind::Main, BendRangeKind::Member}) {
					const uint8_t range = kind == BendRangeKind::Main ? kDefaultMainRange : kDefaultMemberRange;
					set_zone_bend_range(zone, kind, range);
					effects.bend_ranges.push_back(
					    {.zone = zone, .channel = rpn.channel, .kind = kind, .semitones = range});
				}
			}
		}
		return effects;
	}

	/// @brief Sets a zone with the same moves as an MPE configuration message, and no range reset.
	constexpr Effects set_zone(Zone zone, uint8_t members) {
		const MpeZones before = zones_;
		Effects effects;
		effects.moved = zones_.set(zone, members);
		effects.zones_changed = zones_ != before;
		return effects;
	}

	/// @brief Sets a zone as a saved file does: it yields to the other zone (MpeZones::set_yielding), no range reset.
	constexpr Effects set_zone_yielding(Zone zone, uint8_t members) {
		const MpeZones before = zones_;
		Effects effects;
		effects.moved = zones_.set_yielding(zone, members);
		effects.zones_changed = zones_ != before;
		return effects;
	}

	/// @brief Replaces both zones with @p zones as given, resetting no range.
	constexpr Effects set_zones(const MpeZones& zones) {
		Effects effects;
		effects.moved = zones_.moved_to(zones);
		effects.zones_changed = zones_ != zones;
		zones_ = zones;
		return effects;
	}

private:
	static constexpr size_t index(Zone zone) { return zone == Zone::Lower ? 0 : 1; }
	static constexpr size_t index(BendRangeKind kind) { return kind == BendRangeKind::Main ? 0 : 1; }

	MpeZones zones_;
	std::array<std::array<uint8_t, 2>, 2> zone_ranges_{
	    {{kDefaultMainRange, kDefaultMemberRange}, {kDefaultMainRange, kDefaultMemberRange}}};
	std::array<uint8_t, MpeZones::kChannels> channel_ranges_{};
};

} // namespace deluge::midi
