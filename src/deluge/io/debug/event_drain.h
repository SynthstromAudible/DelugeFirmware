#pragma once

/// @file
/// @brief The MIDI debug cable's reader of the event ring: the frames a probe would read, sent on as sysex, and the
///        level command's hash as sysex carries it.

import std;

namespace deluge::debug {

/// @brief One sysex message carrying @p frames: the debug namespace's event-frames command (`03 41`), the frames
///        packed 8 bits to 7 in groups of seven (a byte of high bits, then each byte's low 7 bits).
/// @return its length, or 0 when it does not fit @p out.
std::size_t drainPacket(std::span<std::uint8_t> out, std::span<const std::uint8_t> frames);

/// @brief The most frame bytes whose message fits @p room bytes of a port's send buffer, at most @p cap.
std::size_t framesFitting(std::size_t room, std::size_t cap);

/// @brief The hash a level command carries in five 7-bit bytes, low bits first.
std::uint32_t hashFrom7Bit(std::span<const std::uint8_t, 5> bytes);

/// @brief The app-loop job: while the MIDI debug cable is on, send the event ring's frames down it, as many as its
///        send buffer has room for, and only when its SysEx sender will take them. What it leaves stays in the ring for
///        the next run.
void drainEvents();

} // namespace deluge::debug
