# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for DELUGE_RUNTIMES, which picks the device's C and C++ runtimes at configure."""

from __future__ import annotations

import importlib
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MODULE = ROOT / "cmake" / "deluge_runtimes.cmake"
CMAKE = shutil.which("cmake")

sys.path.insert(0, str(Path(__file__).parent))
import util

task_build = importlib.import_module("task-build")


def write_cache(build_dir: Path, *lines: str) -> None:
    build_dir.mkdir(parents=True, exist_ok=True)
    (build_dir / "CMakeCache.txt").write_text("\n".join(["# cache", *lines]) + "\n")


class ConfiguredRuntimes(unittest.TestCase):
    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.build = Path(self.tmp_dir.name) / "build"

    def tearDown(self):
        self.tmp_dir.cleanup()

    def test_reads_the_cache_entry(self):
        write_cache(self.build, "DELUGE_RUNTIMES:STRING=llvm")
        self.assertEqual(util.configured_runtimes(self.build), "llvm")

    def test_a_cache_without_the_entry_is_gnu(self):
        write_cache(self.build, "CMAKE_CXX_COMPILER:FILEPATH=/x/clang++")
        self.assertEqual(util.configured_runtimes(self.build), "gnu")

    def test_no_tree_is_gnu(self):
        self.assertEqual(util.configured_runtimes(self.build), "gnu")


class EnvironmentAgrees(unittest.TestCase):
    def test_an_unset_environment_takes_the_tree_s_setting(self):
        self.assertIsNone(task_build.runtimes_mismatch("llvm", {}))

    def test_an_agreeing_environment_passes(self):
        self.assertIsNone(
            task_build.runtimes_mismatch("gnu", {"DELUGE_RUNTIMES": "gnu"})
        )

    def test_a_disagreeing_environment_is_refused_with_the_fix(self):
        message = task_build.runtimes_mismatch("gnu", {"DELUGE_RUNTIMES": "llvm"})
        self.assertIsNotNone(message)
        self.assertIn("configured for gnu", message)
        self.assertIn("./dbt configure -f --runtimes llvm", message)


def run_module(tmp: Path, body: str) -> subprocess.CompletedProcess[str]:
    driver = tmp / "driver.cmake"
    driver.write_text(f'include("{MODULE.as_posix()}")\n{body}\n')
    return subprocess.run(
        [CMAKE, "-P", str(driver)], capture_output=True, text=True, check=False
    )


@unittest.skipUnless(CMAKE, "needs cmake")
class CheckingTheSetting(unittest.TestCase):
    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.tmp = Path(self.tmp_dir.name)

    def tearDown(self):
        self.tmp_dir.cleanup()

    def test_gnu_and_llvm_are_accepted(self):
        for value in ("gnu", "llvm"):
            r = run_module(self.tmp, f'deluge_check_runtimes("{value}")\nmessage("ok")')
            self.assertEqual(r.returncode, 0, r.stderr)

    def test_anything_else_is_refused_naming_the_choices(self):
        r = run_module(self.tmp, 'deluge_check_runtimes("newlib")')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("newlib", r.stderr)
        self.assertIn("gnu or llvm", r.stderr)


if __name__ == "__main__":
    unittest.main()
