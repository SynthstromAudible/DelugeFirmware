# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for llvm_root.py: which clang++ and llvm-ar the device build runs, and when a build tree can't be reused."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import llvm_root


def stub(where: Path, name: str) -> Path:
    where.mkdir(parents=True, exist_ok=True)
    tool = where / name
    tool.write_text("#!/bin/sh\n")
    tool.chmod(0o755)
    return tool


class Tools(unittest.TestCase):
    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.tmp = Path(self.tmp_dir.name)
        self.on_path = stub(self.tmp / "path", "clang++")

    def tearDown(self):
        self.tmp_dir.cleanup()

    def test_path_s_tool_without_a_root(self):
        env = {"PATH": str(self.on_path.parent)}
        self.assertEqual(llvm_root.llvm_tool("clang++", env), str(self.on_path))

    def test_the_root_s_tool_over_path_s(self):
        mine = stub(self.tmp / "llvm" / "bin", "clang++")
        env = {
            "PATH": str(self.on_path.parent),
            "DELUGE_LLVM_ROOT": str(self.tmp / "llvm"),
        }
        self.assertEqual(llvm_root.llvm_tool("clang++", env), str(mine))

    def test_a_root_without_the_tool_is_an_error_naming_it(self):
        env = {
            "PATH": str(self.on_path.parent),
            "DELUGE_LLVM_ROOT": str(self.tmp / "none"),
        }
        with self.assertRaises(SystemExit) as caught:
            llvm_root.llvm_tool("llvm-ar", env)
        self.assertIn(str(self.tmp / "none" / "bin" / "llvm-ar"), str(caught.exception))

    def test_a_tool_missing_from_path_is_an_error(self):
        with self.assertRaises(SystemExit):
            llvm_root.llvm_tool("llvm-ar", {"PATH": str(self.on_path.parent)})


class TreeReuse(unittest.TestCase):
    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.tmp = Path(self.tmp_dir.name)
        self.a = stub(self.tmp / "a", "clang++")
        self.b = stub(self.tmp / "b", "clang++")
        self.build = self.tmp / "build"
        self.build.mkdir()

    def tearDown(self):
        self.tmp_dir.cleanup()

    def configure(self, compiler: Path) -> None:
        (self.build / "CMakeCache.txt").write_text(
            f"FOO:BOOL=ON\nCMAKE_CXX_COMPILER:FILEPATH={compiler}\n"
        )

    def test_a_fresh_tree_is_fine(self):
        self.assertIsNone(llvm_root.tree_compiler_mismatch(self.build, str(self.a)))

    def test_the_same_compiler_is_fine_even_through_a_symlink(self):
        link = self.tmp / "link-clang++"
        link.symlink_to(self.a)
        self.configure(link)
        self.assertIsNone(llvm_root.tree_compiler_mismatch(self.build, str(self.a)))

    def test_another_compiler_is_refused_with_how_to_recover(self):
        self.configure(self.a)
        message = llvm_root.tree_compiler_mismatch(self.build, str(self.b))
        self.assertIsNotNone(message)
        self.assertIn(str(self.a), message)
        self.assertIn(str(self.b), message)
        self.assertIn(f"rm -rf {self.build}", message)


if __name__ == "__main__":
    unittest.main()
