#!/usr/bin/env python3
"""Tests for device_check.py's capture analysis: `python3 -m unittest test_device_check`.

Gate device-check-parser:
    device_check's reading of a rig capture's events: the boot's milestones, settings, memory and stack reports are
    read by name; panics, freezes and error-level events are errors; a rig-harness image passes only with its ready
    line and a heartbeat after the app's first frame, and harness lines are never read as log lines (a frame's hex is
    no error)
"""

import unittest

import device_check
from testdata.device_events_fixtures import (
    log_event,
    panic_event,
    rust_event,
    text_event,
)

BOOT = [
    rust_event(
        "boot: Rust/Embassy BSP for RZ/A1L",
        target="deluge_platform_device::runtime::device",
    ),
    rust_event(
        "SDRAM memory image ready", target="deluge_platform_device::runtime::device"
    ),
    log_event(
        "FLASH-SETTINGS",
        channel="settings",
        saved=True,
        type=2,
        major=1,
        minor=3,
        patch=0,
    ),
    log_event("BOOT-MAIN-LOOP", t=1.499, channel="boot"),
    log_event("BOOT-FIRST-FRAME", t=1.52, channel="boot"),
]
NOT_READY = [e for e in BOOT if "SDRAM memory image ready" not in e["text"]]
REPORTS = [
    log_event("CARD-SETTINGS", channel="settings", outcome=0),
    rust_event("sd: card ready, 4096 MB", target="deluge_bsp::sd"),
    log_event(
        "STACK", channel="memory", level="debug", used=4077, free=28691, at="render"
    ),
    log_event(
        "STACK", channel="memory", level="debug", used=3900, free=28868, at="render"
    ),
    log_event(
        "MEM",
        channel="memory",
        sram=1,
        sram_free=2,
        sram_min=3,
        frunk=4,
        frunk_free=5,
        frunk_min=6,
        sdram_free=7,
        sdram_min=8,
        stack=9,
        stack_hw=10,
    ),
]


def check(events: list[dict]) -> dict:
    report = device_check.analyse(events)
    return device_check.verdict(report, 0, 0, expect_harness=True)


def harness(*lines: str) -> list[dict]:
    return [text_event(line) for line in lines]


class Report(unittest.TestCase):
    def test_a_healthy_boot(self):
        r = device_check.analyse([*BOOT, *REPORTS, *harness("@R 1 2250000")])
        self.assertEqual(r["boot"]["main_loop_s"], 1.499)
        self.assertEqual(r["boot"]["first_frame_s"], 1.52)
        self.assertTrue(r["boot"]["sdram_ready"])
        self.assertEqual(r["settings"]["flash"]["major"], 1)
        self.assertEqual(r["settings"]["card"], [{"outcome": 0}])
        self.assertEqual(r["settings"]["sd"], ["sd: card ready, 4096 MB"])
        self.assertEqual(r["memory"]["sdram_free"], 7)
        self.assertEqual(r["memory"]["reports"], 1)
        self.assertEqual(r["stack_guard_max_used"], 4077)
        self.assertEqual(r["harness"]["ready_us"], 2250000)
        self.assertEqual(r["errors"], [])

    def test_a_panic_an_error_level_event_or_a_freeze_is_an_error(self):
        r = device_check.analyse(
            [
                *BOOT,
                panic_event("boom"),
                rust_event("sd: init failed", level="error"),
                text_event("COLLISION at render"),
                rust_event("slow card", level="warn"),
            ]
        )
        self.assertEqual(len(r["errors"]), 3)
        self.assertEqual(r["warnings"], ["WARN  [deluge] slow card"])


class SdramReady(unittest.TestCase):
    def test_a_boot_without_the_ready_line_is_not_ready(self):
        report = device_check.analyse(NOT_READY)
        self.assertFalse(report["boot"]["sdram_ready"])
        self.assertFalse(check(NOT_READY)["sdram_ready"])

    def test_a_boot_with_the_ready_line_is_ready(self):
        self.assertTrue(device_check.analyse(BOOT)["boot"]["sdram_ready"])
        self.assertTrue(check(BOOT)["sdram_ready"])


class HarnessReady(unittest.TestCase):
    def test_harness_ready_is_required(self):
        checks = check(BOOT + harness("@T 0 1600000", "@T 1 1610000"))
        self.assertFalse(checks["harness_ready"])

    def test_ready_and_streaming_after_the_first_frame_pass(self):
        checks = check(
            harness("@R 0 50000")
            + BOOT
            + harness("@T 1 1600000", "@O 2 1600000 128 48 00")
        )
        self.assertTrue(checks["harness_ready"])
        self.assertTrue(checks["harness_streaming"])

    def test_a_stream_that_stops_before_the_app_draws_fails(self):
        checks = check(harness("@R 0 50000", "@T 1 60000") + BOOT)
        self.assertTrue(checks["harness_ready"])
        self.assertFalse(checks["harness_streaming"])

    def test_harness_lines_are_not_log_lines(self):
        # A frame's hex can hold any letters; it is never an error or a setting.
        report = device_check.analyse(
            BOOT + harness("@O 3 1700000 128 48 deadbeefFREEZE")
        )
        self.assertEqual(report["errors"], [])

    def test_without_expect_harness_no_harness_checks(self):
        report = device_check.analyse(BOOT)
        self.assertNotIn("harness_ready", device_check.verdict(report, 0, 0))


class StackPaint(unittest.TestCase):
    def test_the_paint_is_whole_words_of_the_stack(self):
        self.assertEqual(
            device_check.paint_arg(0x20200000, 0x20204002),
            f"0x20200000:0x4000:{device_check.STACK_PAINT:#x}",
        )


if __name__ == "__main__":
    unittest.main()
