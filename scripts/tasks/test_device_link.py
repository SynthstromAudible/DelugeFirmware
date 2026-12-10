#! /usr/bin/env python3
"""Unit tests for device_link.py: the links it runs to reach the pack reserve's fixed point."""

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import device_link
import sdram_pack

HEADER_ONLY = sdram_pack.HEADER.size


class FakeLink:
    """A link whose content packs to `packed(reserve)` and that fails for the reserves in `fails`."""

    def __init__(self, packed, fails=()):
        self.packed = packed
        self.fails = set(fails)
        self.reserves: list[int] = []

    def link(self, reserve: int, quiet: bool) -> int:
        self.reserves.append(reserve)
        return 1 if reserve in self.fails else 0

    def packed_size(self) -> int:
        return self.packed(self.reserves[-1])


class SettleTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.cache = Path(self.tmp.name)

    def settle(self, fake: FakeLink) -> int:
        with contextlib.redirect_stderr(io.StringIO()):
            return device_link.settle(fake.link, fake.packed_size, self.cache)

    def last(self) -> int:
        return int((self.cache / device_link.LAST_RESERVE_FILE).read_text())

    def test_with_no_last_reserve_it_measures_then_relinks_at_the_packed_size(self):
        fake = FakeLink(lambda _: 5000)
        self.assertEqual(self.settle(fake), 0)
        self.assertEqual(fake.reserves, [HEADER_ONLY, 5000])
        self.assertEqual(self.last(), 5000)

    def test_a_last_reserve_that_is_still_the_packed_size_links_once(self):
        (self.cache / device_link.LAST_RESERVE_FILE).write_text("5000")
        fake = FakeLink(lambda _: 5000)
        self.assertEqual(self.settle(fake), 0)
        self.assertEqual(fake.reserves, [5000])

    def test_a_stale_last_reserve_is_replaced_by_the_packed_size(self):
        (self.cache / device_link.LAST_RESERVE_FILE).write_text("6000")
        fake = FakeLink(lambda _: 5000)
        self.assertEqual(self.settle(fake), 0)
        self.assertEqual(fake.reserves, [6000, 5000])
        self.assertEqual(self.last(), 5000)

    def test_a_last_reserve_whose_link_fails_falls_back_to_the_header_alone(self):
        (self.cache / device_link.LAST_RESERVE_FILE).write_text("9000")
        fake = FakeLink(lambda _: 5000, fails={9000})
        self.assertEqual(self.settle(fake), 0)
        self.assertEqual(fake.reserves, [9000, HEADER_ONLY, 5000])

    def test_a_failing_link_fails(self):
        fake = FakeLink(lambda _: 5000, fails={HEADER_ONLY})
        self.assertEqual(self.settle(fake), 1)
        self.assertFalse((self.cache / device_link.LAST_RESERVE_FILE).exists())

    def test_content_that_depends_on_the_reserve_gets_a_second_relink(self):
        fake = FakeLink(lambda reserve: 5000 if reserve < 5000 else 5004)
        self.assertEqual(self.settle(fake), 0)
        self.assertEqual(fake.reserves, [HEADER_ONLY, 5000, 5004])

    def test_a_size_that_does_not_settle_fails(self):
        fake = FakeLink(lambda reserve: reserve + 1)
        self.assertEqual(self.settle(fake), 1)
        self.assertEqual(len(fake.reserves), 1 + device_link.MAX_RELINKS)
        self.assertFalse((self.cache / device_link.LAST_RESERVE_FILE).exists())


if __name__ == "__main__":
    unittest.main()
