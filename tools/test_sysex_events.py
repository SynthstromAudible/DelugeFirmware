# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""sysex_events: the MIDI debug cable's messages: `python3 -m unittest test_sysex_events` (from tools/).

Gate sysex-events:
    an event-frames message gives back the frames the device packed 8 bits to 7, any other message none; the enable
    and level commands carry the bytes the device's debug sysex handler reads (a channel's hash in five 7-bit bytes,
    low first)
"""

import unittest

import sysex_events


class SysexEventsTest(unittest.TestCase):
    def test_unpack_inverts_the_device_s_packing(self):
        # 02 81 7F packed: the high bits (bit 1, for 0x81), then each byte's low 7 bits.
        self.assertEqual(
            sysex_events.unpack_8to7(bytes([0x02, 0x02, 0x01, 0x7F])),
            bytes([0x02, 0x81, 0x7F]),
        )

    def test_a_second_group_follows_seven_bytes(self):
        packed = bytes([0x01, 0x00, 1, 2, 3, 4, 5, 6, 0x01, 0x7F])
        self.assertEqual(
            sysex_events.unpack_8to7(packed), bytes([0x80, 1, 2, 3, 4, 5, 6, 0xFF])
        )

    def test_an_event_frames_message_gives_its_frames(self):
        msg = [0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03, 0x41, 0x02, 0x02, 0x01, 0x7F, 0xF7]
        self.assertEqual(sysex_events.frames_of(msg), bytes([0x02, 0x81, 0x7F]))

    def test_other_messages_give_none(self):
        old_text = [0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03, 0x40, 0x00, 0xF7]
        self.assertIsNone(sysex_events.frames_of(old_text))
        self.assertIsNone(sysex_events.frames_of([0x90, 60, 100]))

    def test_a_level_message_carries_the_hash_in_five_7_bit_bytes(self):
        # The device's spec (event_drain_spec.cpp) reads these same bytes back to rust's hash and level 3.
        self.assertEqual(
            sysex_events.level_message("rust", "warn"),
            [
                0xF0,
                0x00,
                0x21,
                0x7B,
                0x01,
                0x03,
                0x04,
                0x67,
                0x7B,
                0x7E,
                0x69,
                0x01,
                0x03,
                0xF7,
            ],
        )

    def test_a_level_that_is_no_level_is_refused(self):
        with self.assertRaises(ValueError):
            sysex_events.level_message("rust", "loud")

    def test_enable_and_disable(self):
        self.assertEqual(
            sysex_events.enable_message(True),
            [0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03, 0x00, 0x01, 0xF7],
        )
        self.assertEqual(sysex_events.enable_message(False)[-2], 0x00)


if __name__ == "__main__":
    unittest.main()
