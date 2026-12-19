# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for cmake/deluge_link_closure.cmake and link_closure.py: the archives a root reaches, in link order.

Gate link-closure-selftest:
    a tree's link closure lists every static library its roots reach, dependencies first, through OBJECT and INTERFACE
    libraries and $<LINK_ONLY:...>, without imported archives or system libraries, and names the targets behind them
"""

from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import link_closure

REPO = Path(__file__).resolve().parents[2]
PROBE = REPO / "tests/support/cmake/link_closure_probe"


@unittest.skipUnless(
    shutil.which("cmake") and shutil.which("ninja"), "needs cmake and ninja"
)
class Closure(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._tmp = tempfile.TemporaryDirectory()
        cls.tree = Path(cls._tmp.name)
        subprocess.run(
            ["cmake", "-S", str(PROBE), "-B", str(cls.tree), "-G", "Ninja"],
            check=True,
            capture_output=True,
        )

    @classmethod
    def tearDownClass(cls):
        cls._tmp.cleanup()

    def archives(self) -> list[str]:
        return [path.name for path in link_closure.archives(self.tree, "probe")]

    def test_archives_in_link_order(self):
        self.assertEqual(self.archives(), ["libc.a", "libb.a", "liba.a"])

    def test_archive_paths_are_absolute(self):
        self.assertTrue(
            all(
                path.is_absolute() for path in link_closure.archives(self.tree, "probe")
            )
        )

    def test_a_link_only_one_configuration_makes_is_refused(self):
        with tempfile.TemporaryDirectory() as tree:
            result = subprocess.run(
                [
                    "cmake",
                    "-S",
                    str(PROBE),
                    "-B",
                    tree,
                    "-G",
                    "Ninja",
                    "-DPROBE_CONFIG_LINK=ON",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("cannot follow the link", result.stderr)

    def test_targets_name_roots_then_archives(self):
        self.assertEqual(
            link_closure.targets(self.tree, "probe"), ["root", "c", "b", "a"]
        )

    def test_missing_closure_names_the_tree(self):
        with self.assertRaisesRegex(FileNotFoundError, "configure"):
            link_closure.targets(self.tree, "absent")


if __name__ == "__main__":
    unittest.main()
