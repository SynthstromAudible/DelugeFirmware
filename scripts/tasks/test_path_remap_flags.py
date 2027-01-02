# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for path_remap_flags: what it says when rustc cannot name its sysroot."""

from __future__ import annotations

import importlib
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).parent))
task_build = importlib.import_module("task-build")


@unittest.skipIf(os.name == "nt", "the stand-in for rustc is a shell script")
class PathRemapFlags(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def flags(self, script: str) -> list[str]:
        rustc = self.root / "rustc"
        rustc.write_text(f"#!/bin/sh\n{script}\n")
        rustc.chmod(0o755)
        with mock.patch.dict(os.environ, {"PATH": str(self.root)}):
            return task_build.path_remap_flags(self.root)

    def test_a_failure_shows_what_rustc_said(self):
        with self.assertRaises(SystemExit) as raised:
            self.flags("echo 'error: detected conflict' >&2; exit 1")
        self.assertIn("rustc --print sysroot", str(raised.exception))
        self.assertIn("error: detected conflict", str(raised.exception))

    def test_the_sysroot_is_remapped(self):
        self.assertIn(
            "--remap-path-prefix=/elsewhere/rust/=rust/",
            self.flags("echo /elsewhere/rust"),
        )


if __name__ == "__main__":
    unittest.main()
