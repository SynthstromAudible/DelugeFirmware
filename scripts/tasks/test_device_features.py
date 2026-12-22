# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for the device image's cargo features: the event stream, and the log floor C++'s DELUGE_LOG_FLOOR sets,
which reaches the Rust sites as dlog's floor feature."""

from __future__ import annotations

import importlib
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

task_build = importlib.import_module("task-build")


class DeviceFeatures(unittest.TestCase):
    def test_the_floor_names_the_feature(self):
        self.assertEqual(
            task_build.device_feature_args([], "RelWithDebInfo", "trace"),
            ["--no-default-features", "--features", "rtt,floor-trace"],
        )

    def test_an_empty_floor_follows_the_build_type(self):
        self.assertEqual(
            task_build.device_feature_args([], "Release", "")[-1], "rtt,floor-off"
        )
        self.assertEqual(
            task_build.device_feature_args([], "RelWithDebInfo", "")[-1],
            "rtt,floor-debug",
        )
        self.assertEqual(
            task_build.device_feature_args([], "Debug", "")[-1], "rtt,floor-debug"
        )

    def test_a_caller_choosing_the_features_is_left_to_it(self):
        self.assertEqual(
            task_build.device_feature_args(
                ["--no-default-features"], "Release", "trace"
            ),
            [],
        )


class CachedFloor(unittest.TestCase):
    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.build = Path(self.tmp_dir.name)

    def tearDown(self):
        self.tmp_dir.cleanup()

    def test_reads_the_cache_entry(self):
        (self.build / "CMakeCache.txt").write_text(
            "# cache\nDELUGE_LOG_FLOOR:STRING=warn\n"
        )
        self.assertEqual(task_build.cached_floor(self.build), "warn")

    def test_an_unset_or_missing_entry_is_empty(self):
        self.assertEqual(task_build.cached_floor(self.build), "")
        (self.build / "CMakeCache.txt").write_text("DELUGE_LOG_FLOOR:STRING=\n")
        self.assertEqual(task_build.cached_floor(self.build), "")


if __name__ == "__main__":
    unittest.main()
