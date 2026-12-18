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

export module deluge.midi.protocol:clock;
import std.compat;

import deluge.midi.wire;

export namespace deluge::midi {

enum class ClockEventKind : uint8_t { Tick, Start, Continue, Stop, SongPosition };

/// @brief A received timing message: its kind, the stamp it arrived with, and for a song position the 14-bit position
/// in MIDI beats (sixteenth notes; 0 for the other kinds).
struct ClockEvent {
	ClockEventKind kind;
	uint32_t stamp;
	uint16_t song_position;
};

/// @brief The timing event @p message carries, stamped @p stamp; nothing for any other message. What the event does to
/// playback (following, echo guards, position scaling) is the receiver's policy.
[[nodiscard]] constexpr std::optional<ClockEvent> decode_clock(const Message& message, uint32_t stamp) {
	const auto event = [stamp](ClockEventKind kind, uint16_t position = 0) {
		return ClockEvent{.kind = kind, .stamp = stamp, .song_position = position};
	};
	switch (message.kind) {
	case Kind::Clock:
		return event(ClockEventKind::Tick);
	case Kind::Start:
		return event(ClockEventKind::Start);
	case Kind::Continue:
		return event(ClockEventKind::Continue);
	case Kind::Stop:
		return event(ClockEventKind::Stop);
	case Kind::SongPosition:
		return event(ClockEventKind::SongPosition, message.song_position());
	default:
		return std::nullopt;
	}
}

} // namespace deluge::midi
