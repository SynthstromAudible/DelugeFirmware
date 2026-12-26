# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""check_device_events: `python3 -m unittest test_check_device_events` (from tools/).

Gate device-events-contract:
    every event tools/device_events.py declares is a site (or, for a Rust event, a log message) in the sources, and
    each of its formats names every required field and no field the declaration does not list; the fixtures the
    tools' tests build carry the keys the decoder's JSON does
"""

import unittest

import check_device_events as c
from device_events import Event, fields
from testdata.device_events_fixtures import (
    log_event,
    panic_event,
    rust_event,
    text_event,
)


class Formats(unittest.TestCase):
    def test_finds_each_format_and_joins_adjacent_literals(self):
        text = 'a::info("MEM sram={sram} "\n "free={free}"_f, x, y); b("plain");'
        self.assertEqual(c.formats_in(text), ["MEM sram={sram} free={free}"])

    def test_an_escaped_quote_stays_in_its_literal(self):
        self.assertEqual(
            c.formats_in(r'x("say \"hi\" {n}"_f, 1);'), [r"say \"hi\" {n}"]
        )

    def test_names_placeholders_and_skips_escaped_braces(self):
        self.assertEqual(c.placeholders("X {a} {{lit}} {b:x} {}"), ["a", "b"])


EVENTS = {
    "MEM": Event("MEM", frozenset({"sram"}), frozenset({"free"})),
    "BENCH-PARKED": Event("BENCH-PARKED", frozenset(), rust=True),
}
RUST = {"d.rs": 'log::info!(target: "bench", "BENCH-PARKED pads off");'}


class Contract(unittest.TestCase):
    def test_a_matching_site_passes(self):
        cpp = {"m.cpp": 'x::info("MEM sram={sram} free={free}"_f, 1, 2);'}
        self.assertEqual(c.problems(EVENTS, cpp, RUST), [])

    def test_an_optional_field_may_be_left_out(self):
        cpp = {"m.cpp": 'x::info("MEM sram={sram}"_f, 1);'}
        self.assertEqual(c.problems(EVENTS, cpp, RUST), [])

    def test_an_event_the_sdk_writes_needs_no_site_here(self):
        events = {
            "CHANNEL-LEVEL": Event("CHANNEL-LEVEL", frozenset(), rust=True, sdk=True)
        }
        self.assertEqual(c.problems(events, {}, {}), [])

    def test_an_event_the_decoder_names_needs_no_site(self):
        events = {"CONTRACT": Event("CONTRACT", frozenset(), decoder=True)}
        self.assertEqual(c.problems(events, {}, {}), [])

    def test_a_missing_event_or_field_is_named(self):
        cpp = {"m.cpp": 'x::info("MEM free={free}"_f, 2);'}
        found = c.problems(EVENTS, cpp, {"d.rs": '"BENCH-PARKEDX"'})
        self.assertTrue(any("MEM" in p and "sram" in p for p in found), found)
        self.assertTrue(any("BENCH-PARKED" in p for p in found), found)

    def test_an_undeclared_field_is_named(self):
        cpp = {"m.cpp": 'x::info("MEM sram={sram} extra={extra}"_f, 1, 2);'}
        found = c.problems(EVENTS, cpp, RUST)
        self.assertTrue(any("extra" in p for p in found), found)

    def test_a_longer_name_is_another_event(self):
        cpp = {"m.cpp": 'x::info("MEM-X a={a}"_f, 1); x::info("MEM sram={sram}"_f, 1);'}
        self.assertEqual(c.problems(EVENTS, cpp, RUST), [])

    def test_the_sources_hold_to_the_declared_events(self):
        self.assertEqual(c.check(), [])


class Fixtures(unittest.TestCase):
    def test_a_site_event_has_the_decoders_keys(self):
        e = log_event("MEM", t=1.5, channel="memory", sram=3)
        self.assertEqual(fields(e, "MEM"), {"sram": 3})
        self.assertEqual(e["text"], "MEM sram=3")
        self.assertEqual(e["display"], "1.500000 INFO  [memory] MEM sram=3")

    def test_the_other_kinds(self):
        self.assertEqual(rust_event("BENCH-PARKED off")["event"], "BENCH-PARKED")
        self.assertNotIn("event", rust_event("slow"))
        self.assertEqual(
            rust_event("slow", level="warn", target="sd")["display"], "WARN  [sd] slow"
        )
        self.assertEqual(text_event("@R 1")["display"], "@R 1")
        self.assertEqual(panic_event("boom")["display"], "PANIC: boom")
        with self.assertRaises(ValueError):
            fields(text_event("x"), "MEM")


if __name__ == "__main__":
    unittest.main()
