/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include <cassert>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <utility>

/// Get the number of bytes associated with the provided status byte.
size_t bytesPerStatusMessage(uint8_t status);

/// Container for a MIDI status message.
///
/// See https://michd.me/jottings/midi-message-format-reference/ for a reference on the different status types and MIDI
/// encoding in general.
struct MIDIMessage {
	/// Status type. If 0xF, the channel represents the specific system function
	uint8_t statusType;
	/// Channel, or data field for system function
	uint8_t channel;
	/// Optional data byte 1
	uint8_t data1;
	/// Optional data byte 2
	uint8_t data2;

	[[gnu::always_inline]] [[nodiscard]] bool isSystemMessage() const { return statusType == 0x0f; }

	friend constexpr bool operator==(MIDIMessage, MIDIMessage) = default;

	/// @name Constructors for certain types of message
	/// @{

	static MIDIMessage noteOff(uint8_t channel, uint8_t note, uint8_t velocity) {
		return MIDIMessage{.statusType = 0b1000, .channel = channel, .data1 = note, .data2 = velocity};
	}

	static MIDIMessage noteOn(uint8_t channel, uint8_t note, uint8_t velocity) {
		return MIDIMessage{.statusType = 0b1001, .channel = channel, .data1 = note, .data2 = velocity};
	}

	static MIDIMessage polyphonicAftertouch(uint8_t channel, uint8_t note, uint8_t aftertouch) {
		return MIDIMessage{.statusType = 0b1010, .channel = channel, .data1 = note, .data2 = aftertouch};
	}

	static MIDIMessage cc(uint8_t channel, uint8_t cc, uint8_t value) {
		return MIDIMessage{.statusType = 0b1011, .channel = channel, .data1 = cc, .data2 = value};
	}

	static MIDIMessage programChange(uint8_t channel, uint8_t program) {
		return MIDIMessage{.statusType = 0b1100, .channel = channel, .data1 = program, .data2 = 0};
	}

	static MIDIMessage channelAftertouch(uint8_t channel, uint8_t aftertouch) {
		return MIDIMessage{.statusType = 0b1101, .channel = channel, .data1 = aftertouch, .data2 = 0};
	}

	/// Bend is 14 bits
	static MIDIMessage pitchBend(uint8_t channel, uint16_t bend) {
		return MIDIMessage{
		    .statusType = 0b1110,
		    .channel = channel,
		    .data1 = static_cast<uint8_t>(bend & 0x7f),
		    .data2 = static_cast<uint8_t>((bend >> 7) & 0x7f),
		};
	}

	static MIDIMessage realtimeClock() {
		return MIDIMessage{.statusType = 0x0F, .channel = 0x08, .data1 = 0, .data2 = 0};
	}

	static MIDIMessage realtimeStart() {
		return MIDIMessage{.statusType = 0x0F, .channel = 0x0A, .data1 = 0, .data2 = 0};
	}

	static MIDIMessage realtimeContinue() {
		return MIDIMessage{.statusType = 0x0F, .channel = 0x0B, .data1 = 0, .data2 = 0};
	}

	static MIDIMessage realtimeStop() {
		return MIDIMessage{.statusType = 0x0F, .channel = 0x0C, .data1 = 0, .data2 = 0};
	}

	static MIDIMessage systemPositionPointer(uint16_t position) {
		uint8_t positionPointerLSB = position & (uint32_t)0x7F;
		uint8_t positionPointerMSB = (position >> 7) & (uint32_t)0x7F;
		return MIDIMessage{
		    .statusType = 0x0F, .channel = 0x02, .data1 = positionPointerLSB, .data2 = positionPointerMSB};
	}

	/// @}
};

static_assert(sizeof(MIDIMessage) == 4);

namespace deluge::midi {

/// @brief What a MIDI 1.0 message is, keyed on its wire status byte with the channel bits clear: a voice kind's value
///        is its status nibble in the high bits, a system kind's its whole status byte.
enum class Kind : uint8_t {
	NoteOff = 0x80,
	NoteOn = 0x90,
	PolyAftertouch = 0xA0,
	ControlChange = 0xB0,
	ProgramChange = 0xC0,
	ChannelAftertouch = 0xD0,
	PitchBend = 0xE0,
	SysExStart = 0xF0,
	TimeCode = 0xF1,
	SongPosition = 0xF2,
	SongSelect = 0xF3,
	UndefinedF4 = 0xF4,
	UndefinedF5 = 0xF5,
	TuneRequest = 0xF6,
	SysExEnd = 0xF7,
	Clock = 0xF8,
	UndefinedF9 = 0xF9,
	Start = 0xFA,
	Continue = 0xFB,
	Stop = 0xFC,
	UndefinedFD = 0xFD,
	ActiveSensing = 0xFE,
	Reset = 0xFF,
};

/// @brief How many bytes a message takes on the wire, its status byte included.
/// @param status A status byte (a data byte counts as a 3-byte status, as the DIN parser has always read it).
/// @return 1, 2 or 3; a SysEx start or end counts 1, its body being streamed apart.
[[nodiscard]] constexpr size_t bytes_per_status(uint8_t status) {
	switch (status) {
	case 0xF0:
	case 0xF4:
	case 0xF5:
	case 0xF6:
	case 0xF7:
	case 0xF8:
	case 0xF9:
	case 0xFA:
	case 0xFB:
	case 0xFC:
	case 0xFD:
	case 0xFE:
	case 0xFF:
		return 1;
	case 0xF1:
	case 0xF3:
		return 2;
	default:
		return (status >> 4 == 0x0C || status >> 4 == 0x0D) ? 2 : 3;
	}
}

/// @brief A MIDI 1.0 message, exactly as it goes over the wire: its kind, its channel and its two data bytes.
///
/// A system kind carries channel 0. The data bytes a kind does not use hold whatever arrived with it (a DIN parser's
/// stale bytes included), so a message forwarded is the message received.
struct Message {
	Kind kind;
	uint8_t channel;
	uint8_t data1;
	uint8_t data2;

	friend constexpr bool operator==(Message, Message) = default;

	/// @brief Whether this is a system message (its status byte 0xF0 or above).
	[[nodiscard]] constexpr bool is_system() const { return std::to_underlying(kind) >= 0xF0; }

	/// @brief The status byte: the kind ORed with the channel, unmasked, for voice kinds; the kind for system kinds.
	[[nodiscard]] constexpr uint8_t status_byte() const {
		return is_system() ? std::to_underlying(kind) : static_cast<uint8_t>(std::to_underlying(kind) | channel);
	}

	/// @brief The message a received status byte and its data bytes make, the data bytes kept as given.
	/// @param status A status byte, 0x80 or above.
	/// @param data1 The first data byte.
	/// @param data2 The second data byte.
	/// @return A voice kind and channel from a voice status; the system kind, channel 0, from a system status.
	[[nodiscard]] static constexpr Message from_status(uint8_t status, uint8_t data1, uint8_t data2) {
		assert(status >= 0x80);
		if (status >= 0xF0) {
			return Message{.kind = Kind{status}, .channel = 0, .data1 = data1, .data2 = data2};
		}
		return Message{.kind = Kind{static_cast<uint8_t>(status & 0xF0)},
		               .channel = static_cast<uint8_t>(status & 0x0F),
		               .data1 = data1,
		               .data2 = data2};
	}

	/// @name Factories, one for each message the firmware sends. None clamps its arguments.
	/// @{
	[[nodiscard]] static constexpr Message note_off(uint8_t channel, uint8_t note, uint8_t velocity) {
		return Message{.kind = Kind::NoteOff, .channel = channel, .data1 = note, .data2 = velocity};
	}
	[[nodiscard]] static constexpr Message note_on(uint8_t channel, uint8_t note, uint8_t velocity) {
		return Message{.kind = Kind::NoteOn, .channel = channel, .data1 = note, .data2 = velocity};
	}
	[[nodiscard]] static constexpr Message poly_aftertouch(uint8_t channel, uint8_t note, uint8_t value) {
		return Message{.kind = Kind::PolyAftertouch, .channel = channel, .data1 = note, .data2 = value};
	}
	[[nodiscard]] static constexpr Message control_change(uint8_t channel, uint8_t controller, uint8_t value) {
		return Message{.kind = Kind::ControlChange, .channel = channel, .data1 = controller, .data2 = value};
	}
	[[nodiscard]] static constexpr Message program_change(uint8_t channel, uint8_t program) {
		return Message{.kind = Kind::ProgramChange, .channel = channel, .data1 = program, .data2 = 0};
	}
	[[nodiscard]] static constexpr Message channel_aftertouch(uint8_t channel, uint8_t value) {
		return Message{.kind = Kind::ChannelAftertouch, .channel = channel, .data1 = value, .data2 = 0};
	}
	/// @param bend The 14-bit bend, 0x2000 centred.
	[[nodiscard]] static constexpr Message pitch_bend(uint8_t channel, uint16_t bend) {
		return Message{.kind = Kind::PitchBend,
		               .channel = channel,
		               .data1 = static_cast<uint8_t>(bend & 0x7F),
		               .data2 = static_cast<uint8_t>((bend >> 7) & 0x7F)};
	}
	[[nodiscard]] static constexpr Message clock() { return system(Kind::Clock); }
	[[nodiscard]] static constexpr Message start() { return system(Kind::Start); }
	[[nodiscard]] static constexpr Message continue_playback() { return system(Kind::Continue); }
	[[nodiscard]] static constexpr Message stop() { return system(Kind::Stop); }
	/// @param position The 14-bit song position, in sixteenth notes.
	[[nodiscard]] static constexpr Message song_position(uint16_t position) {
		return Message{.kind = Kind::SongPosition,
		               .channel = 0,
		               .data1 = static_cast<uint8_t>(position & 0x7F),
		               .data2 = static_cast<uint8_t>((position >> 7) & 0x7F)};
	}
	/// @}

	/// @brief The 14-bit value of a `PitchBend`.
	[[nodiscard]] constexpr uint16_t bend() const {
		assert(kind == Kind::PitchBend);
		return fourteen_bits();
	}

	/// @brief The 14-bit position of a `SongPosition`.
	[[nodiscard]] constexpr uint16_t song_position() const {
		assert(kind == Kind::SongPosition);
		return fourteen_bits();
	}

private:
	[[nodiscard]] static constexpr Message system(Kind kind) {
		return Message{.kind = kind, .channel = 0, .data1 = 0, .data2 = 0};
	}
	[[nodiscard]] constexpr uint16_t fourteen_bits() const { return static_cast<uint16_t>(data1 | (data2 << 7)); }
};

static_assert(sizeof(Message) == 4);

} // namespace deluge::midi
