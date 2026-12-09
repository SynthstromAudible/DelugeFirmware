# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for build_identity.py: the commit and dirty flag dbt hands the identity crate, rewritten only on change."""

from __future__ import annotations

import subprocess
import tempfile
import unittest
from pathlib import Path

import build_identity as bi


def git(root: Path, *args: str) -> str:
    return subprocess.run(
        ["git", "-c", "user.name=t", "-c", "user.email=t@t", "-C", str(root), *args],
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()


class Reading(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_outside_a_work_tree_it_is_unknown_and_clean(self):
        self.assertEqual(bi.read_identity(self.root), ("unknown", False))

    def test_a_clean_tree_is_its_short_commit_clean(self):
        git(self.root, "init", "-q")
        (self.root / "a.txt").write_text("a\n")
        git(self.root, "add", ".")
        git(self.root, "commit", "-qm", "a")
        self.assertEqual(
            bi.read_identity(self.root),
            (git(self.root, "rev-parse", "--short", "HEAD"), False),
        )

    def test_a_changed_file_is_dirty(self):
        git(self.root, "init", "-q")
        (self.root / "a.txt").write_text("a\n")
        git(self.root, "add", ".")
        git(self.root, "commit", "-qm", "a")
        (self.root / "a.txt").write_text("b\n")
        self.assertTrue(bi.read_identity(self.root)[1])


class Writing(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = Path(self.tmp.name) / "build" / "build_identity.txt"

    def tearDown(self):
        self.tmp.cleanup()

    def test_writes_commit_then_dirty_flag(self):
        self.assertTrue(bi.write_identity(self.path, ("abc1234", True)))
        self.assertEqual(self.path.read_text(), "abc1234\n1\n")

    def test_the_same_identity_leaves_the_file_untouched(self):
        bi.write_identity(self.path, ("abc1234", False))
        before = self.path.stat().st_mtime_ns
        self.assertFalse(bi.write_identity(self.path, ("abc1234", False)))
        self.assertEqual(self.path.stat().st_mtime_ns, before)

    def test_a_changed_identity_rewrites_it(self):
        bi.write_identity(self.path, ("abc1234", False))
        self.assertTrue(bi.write_identity(self.path, ("abc1234", True)))
        self.assertEqual(self.path.read_text(), "abc1234\n1\n")


class Environment(unittest.TestCase):
    def test_names_the_file_it_wrote(self):
        with tempfile.TemporaryDirectory() as tmp:
            env = bi.identity_env(Path(tmp), Path(tmp) / "build")
            path = Path(env[bi.IDENTITY_ENV])
            self.assertEqual(path, Path(tmp) / "build" / "build_identity.txt")
            self.assertEqual(path.read_text(), "unknown\n0\n")


if __name__ == "__main__":
    unittest.main()
