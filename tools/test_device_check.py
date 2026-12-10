#!/usr/bin/env python3
"""Tests for device_check.py's capture analysis: `python3 -m unittest test_device_check`.

Gate device-check-parser:
    device_check's reading of a rig capture: a rig-harness image passes only with its ready line and a heartbeat after
    the app's first frame, and harness lines are never read as log lines (a frame's hex is no error)
"""

import unittest

import device_check

BOOT = [
    "INFO  [deluge_bsp_rust::runtime::device] deluge-rust: boot — Rust/Embassy BSP for RZ/A1L",
    "INFO  [deluge_platform_device::runtime::device] deluge-rust: SDRAM memory image ready",
    "1.499: deluge.cpp:700: going into main loop",
    "1.520: oled.cpp:90: first OLED frame sent",
]
NOT_READY = [line for line in BOOT if "SDRAM memory image ready" not in line]


def check(lines: list[str]) -> dict:
    report = device_check.analyse(lines)
    return device_check.verdict(report, 0, 0, expect_harness=True)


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
        checks = check(BOOT + ["@T 0 1600000", "@T 1 1610000"])
        self.assertFalse(checks["harness_ready"])

    def test_ready_and_streaming_after_the_first_frame_pass(self):
        checks = check(
            ["@R 0 50000"] + BOOT + ["@T 1 1600000", "@O 2 1600000 128 48 00"]
        )
        self.assertTrue(checks["harness_ready"])
        self.assertTrue(checks["harness_streaming"])

    def test_a_stream_that_stops_before_the_app_draws_fails(self):
        checks = check(["@R 0 50000", "@T 1 60000"] + BOOT)
        self.assertTrue(checks["harness_ready"])
        self.assertFalse(checks["harness_streaming"])

    def test_harness_lines_are_not_log_lines(self):
        # A frame's hex can hold any letters; it is never an error or a setting.
        report = device_check.analyse(BOOT + ["@O 3 1700000 128 48 deadbeefFREEZE"])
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
