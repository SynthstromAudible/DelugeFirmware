#pragma once

/// @file
/// @brief The MIDI debug cable's reader of the event ring: the frames a probe would read, sent on as sysex, and the
///        level command's hash as sysex carries it.

import std;
import deluge.midi.device;
import deluge.midi.seven_bit;

namespace deluge::debug {

/// @brief The device the MIDI debug cable drains the event ring to (the debug sysex command turns it on and off); null
///        while it is off.
extern deluge::midi::Device* debug_cable;

/// @brief One sysex message carrying @p frames: the debug namespace's event-frames command (`03 41`), the frames
///        packed 8 bits to 7 in groups of seven (a byte of high bits, then each byte's low 7 bits).
/// @return its length, or 0 when it does not fit @p out.
std::size_t drainPacket(std::span<std::uint8_t> out, std::span<const std::uint8_t> frames);

/// @brief The longest message drainPacket makes from @p frames bytes: the header, the packed frames, the terminator.
///        Compile-time only, so its division never reaches the device.
consteval std::size_t drainPacketMax(std::size_t frames) {
	return 7 + midi::seven_bit::packed_size(frames) + 1;
}

/// @brief The hash a level command carries in five 7-bit bytes, low bits first.
std::uint32_t hashFrom7Bit(std::span<const std::uint8_t, 5> bytes);

/// @brief A level command, as the debug namespace's handler gets it (`[03][04][hash: five 7-bit bytes][level]`): the
///        channel hash and the level; nothing for a short message or another subcommand.
std::optional<std::pair<std::uint32_t, std::uint8_t>> levelCommand(std::span<const std::uint8_t> data);

/// @brief The app-loop job: while the MIDI debug cable is on and its SysEx sender is idle, send the event ring's frames
///        down it, one message at a time. The sender holds the whole message and sends it as the port drains; what the
///        drain leaves stays in the ring for the next run.
void drainEvents();

} // namespace deluge::debug
