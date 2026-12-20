# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The MIDI debug cable's messages: the event frames the device drains to it, and the commands that turn the drain on
and set channel levels.

The device sends the event ring's frames in the debug namespace's event-frames message, `F0 00 21 7B 01 03 41
<frames, packed 8 bits to 7> F7`: the same frames a probe reads from RTT up 0, which `deluge-events` decodes.
"""

from __future__ import annotations

import deluge_events

# The developer sysex header and the debug namespace.
HEADER = bytes([0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03])
# The debug namespace's commands: turn the drain on or off, set a channel's level, and the device's event frames.
ENABLE = 0x00
LEVEL = 0x04
EVENT_FRAMES = 0x41


def unpack_8to7(data: bytes) -> bytes:
    """The bytes the device packed 8 bits to 7: groups of a high-bits byte and up to seven low-7 bytes."""
    out = bytearray()
    for at in range(0, len(data), 8):
        high, group = data[at], data[at + 1 : at + 8]
        out += bytes(b | (0x80 if high & (1 << i) else 0) for i, b in enumerate(group))
    return bytes(out)


def frames_of(message) -> bytes | None:
    """The event frames an event-frames message carries; None for any other message."""
    m = bytes(message)
    if not (
        m.startswith(HEADER)
        and len(m) > len(HEADER) + 1
        and m[len(HEADER)] == EVENT_FRAMES
        and m[-1] == 0xF7
    ):
        return None
    return unpack_8to7(m[len(HEADER) + 1 : -1])


def enable_message(on: bool) -> list[int]:
    """The command that starts (or stops) the device draining its event ring to the cable it arrives on."""
    return [*HEADER, ENABLE, 1 if on else 0, 0xF7]


def level_message(name: str, level: str) -> list[int]:
    """The command that sets channel @p name to @p level: its hash in five 7-bit bytes, low first, then the level."""
    if level not in deluge_events.LEVELS:
        raise ValueError(
            f"no level {level!r}: one of {', '.join(deluge_events.LEVELS)}"
        )
    h = deluge_events.channel_hash(name)
    return [
        *HEADER,
        LEVEL,
        *((h >> (7 * i)) & 0x7F for i in range(5)),
        deluge_events.LEVELS.index(level),
        0xF7,
    ]
