# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""compare.py's reading: projection, line matching, locations.

Gate log-round-trip-selftest:
    the round trip's comparison keeps a decoded stream's log events only, and reports no records, a count unlike the
    fixture's calls, or a record whose channel, level, text or fields differ from the host's, or that is located
    anywhere but its fixture call's line
"""

import unittest

import compare


class Compare(unittest.TestCase):
    def test_channel_hashes_reads_each_record_s_first_word(self):
        section = bytes.fromhex("e7bd3f1d00300100669aca0104300100")
        self.assertEqual(compare.channel_hashes(section), [0x1D3FBDE7, 0x01CA9A66])

    def test_the_records_must_name_every_channel_the_host_logs_on(self):
        host = ['{"channel": "rust"}', '{"channel": "storage"}', '{"channel": "rust"}']
        good = bytes.fromhex("e7bd3f1d00300100669aca0104300100")
        self.assertEqual(compare.channel_differences(host, good), [])
        self.assertEqual(len(compare.channel_differences(host, good[:8])), 1)
        self.assertEqual(len(compare.channel_differences(host, b"")), 1)

    def test_channel_names_reads_each_record_past_padding(self):
        self.assertEqual(
            compare.channel_names(b"\x07fixture\x00\x00\x04rust"), ["fixture", "rust"]
        )
        self.assertEqual(compare.channel_names(b"\x07fix"), [])

    def test_the_names_must_be_the_channels_the_host_logs_on(self):
        host = ['{"channel": "fixture"}', '{"channel": "fixture"}']
        self.assertEqual(compare.name_differences(host, b"\x07fixture"), [])
        self.assertEqual(len(compare.name_differences(host, b"")), 1)
        self.assertEqual(len(compare.name_differences(host, b"\x07fixture\x04rust")), 1)

    def test_the_same_records_compare_equal(self):
        host = ['{"channel":"fixture","level":"info","text":"n=1","fields":{"0":1}}']
        device = [
            '{"t":0,"kind":"heartbeat","build_id":"","tick_hz":1,"drops":0}',
            '{"t":0,"kind":"log","site":16,"file":"/r/fixture.cpp","line":12,"channel":"fixture","level":"info","text":"n=1","fields":{"0":1}}',
        ]
        self.assertEqual(compare.differences(host, device, [12]), [])

    def test_a_different_text_is_a_difference(self):
        host = ['{"channel":"fixture","level":"info","text":"n=1","fields":{}}']
        device = [
            '{"t":0,"kind":"log","site":16,"file":"/r/fixture.cpp","line":12,"channel":"fixture","level":"info","text":"n=2","fields":{}}'
        ]
        self.assertEqual(len(compare.differences(host, device, [12])), 1)

    def test_a_wrong_location_is_a_difference(self):
        host = ['{"channel":"fixture","level":"info","text":"n=1","fields":{}}']
        device = [
            '{"t":0,"kind":"log","site":16,"file":"/r/fixture.cpp","line":13,"channel":"fixture","level":"info","text":"n=1","fields":{}}'
        ]
        self.assertIn("line 13", compare.differences(host, device, [12])[0])

    def test_nothing_on_both_sides_is_a_difference(self):
        self.assertTrue(compare.differences([], [], [12]))

    def test_fewer_records_than_fixture_calls_is_a_difference(self):
        host = ['{"channel":"fixture","level":"info","text":"n=1","fields":{}}']
        device = [
            '{"t":0,"kind":"log","site":16,"file":"/r/fixture.cpp","line":12,"channel":"fixture","level":"info","text":"n=1","fields":{}}'
        ]
        self.assertTrue(compare.differences(host, device, [12, 13]))

    def test_call_lines_are_the_fixture_calls(self):
        lines = compare.call_lines("x\n\tfixture::info(1);\ny\n\tfixture::warn(2);\n")
        self.assertEqual(lines, [2, 4])


if __name__ == "__main__":
    unittest.main()
