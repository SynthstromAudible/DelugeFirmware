#pragma once

/// @file
/// @brief The remote display: the main panel's frames, mirrored as SysEx to a MIDI device that asks for them.

import std.compat;

import deluge.midi.device;

namespace deluge::app::remote_display {

/// @brief The bytes of one main-panel frame: 128 columns of six 8-pixel pages, as the shell sends the panel.
inline constexpr std::size_t kFrameBytes = 768;

/// @brief The frame the shell just sent the main panel (`ui::shell::MirrorSink`): kept, and sent as a delta to a
///        device streaming the display. The bytes stay the shell's, read again by each later send.
/// @param bytes The frame; ignored when shorter than `kFrameBytes`.
void show_frame(std::span<const uint8_t> bytes, uint16_t width, uint16_t height);

/// @brief A HID SysEx command from @p from (`MidiEngine`'s HID handler).
///
/// `data[1]` names the request: 0 the display, 2 the card's current read block. For the display, `data[2]` is the
/// mode: 0 one whole frame, 1 one whole frame run-length packed, 2 two seconds of deltas, 3 the same starting from a
/// whole frame.
/// @param data The command, from its command byte. @param len Its length.
void received(deluge::midi::GroupRef from, const uint8_t* data, int32_t len);

/// @brief Add the job that retries a delta the device's send buffer had no room for.
void register_job();

} // namespace deluge::app::remote_display
