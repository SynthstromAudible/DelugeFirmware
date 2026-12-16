/*
 * Copyright © 2021-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "io/midi/device_app.h" // IWYU pragma: export — the legacy tree's name for io/midi/device_app.h
#include "midi/device.h"
#include "midi/message.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/expression_input.h"
#include "midi/protocol/group_protocol.h"
#include "midi/protocol/mpe_zones.h"
#include "model/model_stack.h"
#include "util/c_string.h"
#include <array>
#include <cstdint>
#include <optional>

// These numbers are what get stored just in the internal Deluge flash memory to represent things.
#define VENDOR_ID_NONE 0
#define VENDOR_ID_UPSTREAM_USB 1
#define VENDOR_ID_DIN 2
#define VENDOR_ID_UPSTREAM_USB2 3
#define VENDOR_ID_UPSTREAM_USB3 4

#define MIDI_DIRECTION_INPUT_TO_DELUGE 0
#define MIDI_DIRECTION_OUTPUT_FROM_DELUGE 1

#define MPE_ZONE_LOWER_NUMBERED_FROM_0 0
#define MPE_ZONE_UPPER_NUMBERED_FROM_0 1

/// The protocol direction for the app's `MIDI_DIRECTION_INPUT_TO_DELUGE`/`OUTPUT_FROM_DELUGE` (a menu's index).
[[nodiscard]] inline deluge::midi::Direction midiDirection(int32_t whichDirection) {
	return whichDirection == MIDI_DIRECTION_OUTPUT_FROM_DELUGE ? deluge::midi::Direction::Out
	                                                           : deluge::midi::Direction::In;
}

/// `channel`'s MPE zone as the app numbers it (`MIDI_CHANNEL_MPE_LOWER_ZONE`/`UPPER_ZONE`), or the channel itself.
[[nodiscard]] inline int32_t channelOrZone(const deluge::midi::MpeZones& zones, int32_t channel) {
	const auto zone = zones.zone_of(static_cast<uint8_t>(channel));
	if (!zone) {
		return channel;
	}
	return *zone == deluge::midi::Zone::Lower ? MIDI_CHANNEL_MPE_LOWER_ZONE : MIDI_CHANNEL_MPE_UPPER_ZONE;
}

/// The zone a learned `channelOrZone` names: only `MIDI_CHANNEL_MPE_LOWER_ZONE`/`UPPER_ZONE` do; a channel, a CC
/// (`channel + IS_A_CC`) or a program change names none.
[[nodiscard]] inline std::optional<deluge::midi::Zone> mpeZoneOf(int32_t channelOrZone) {
	switch (channelOrZone) {
	case MIDI_CHANNEL_MPE_LOWER_ZONE:
		return deluge::midi::Zone::Lower;
	case MIDI_CHANNEL_MPE_UPPER_ZONE:
		return deluge::midi::Zone::Upper;
	default:
		return std::nullopt;
	}
}
/// The app's zone index (`MPE_ZONE_LOWER_NUMBERED_FROM_0`/`UPPER_`) for a protocol zone.
[[nodiscard]] inline int32_t mpeZoneIndexOf(deluge::midi::Zone zone) {
	return zone == deluge::midi::Zone::Lower ? MPE_ZONE_LOWER_NUMBERED_FROM_0 : MPE_ZONE_UPPER_NUMBERED_FROM_0;
}
/// The protocol bend range kind for the app's `BEND_RANGE_MAIN`/`BEND_RANGE_FINGER_LEVEL`, and back.
[[nodiscard]] inline deluge::midi::BendRangeKind bendRangeKindOf(int32_t whichBendRange) {
	return whichBendRange == BEND_RANGE_MAIN ? deluge::midi::BendRangeKind::Main : deluge::midi::BendRangeKind::Member;
}
[[nodiscard]] inline int32_t whichBendRangeOf(deluge::midi::BendRangeKind kind) {
	return kind == deluge::midi::BendRangeKind::Main ? BEND_RANGE_MAIN : BEND_RANGE_FINGER_LEVEL;
}

// A channel's last expression values (`GroupProtocol::expression_values`) are full-range 16-bit values, scaled up from
// 7 or 14-bit MIDI, to be scaled up again to 32-bit for use: X and Y may be negative, Z only positive. They are for
// MelodicInstruments; a Drum keeps its own.
static_assert(deluge::midi::GroupProtocol::kExpressionDimensions == kNumExpressionDimensions);

enum class clock_setting { NONE, RECEIVE, SEND, BOTH };
