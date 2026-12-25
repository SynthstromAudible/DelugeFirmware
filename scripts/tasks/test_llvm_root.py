# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for llvm_root.py: which LLVM tools the device build runs, and when a build tree can't be reused."""

from __future__ import annotations

import os
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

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
        # The dbt toolchain's ATfE bin/, the default, and a PATH clang that must never be taken.
        self.pack = self.tmp / "pack"
        self.in_pack = stub(self.pack, "clang++")
        self.on_path = stub(self.tmp / "path", "clang++")
        self.env = {"PATH": str(self.on_path.parent)}

    def tearDown(self):
        self.tmp_dir.cleanup()

    def test_the_toolchain_s_tool_without_a_root(self):
        self.assertEqual(
            llvm_root.llvm_tool("clang++", self.pack, self.env), str(self.in_pack)
        )

    def test_the_root_s_tool_over_the_toolchain_s(self):
        mine = stub(self.tmp / "llvm" / "bin", "clang++")
        env = {**self.env, "DELUGE_LLVM_ROOT": str(self.tmp / "llvm")}
        self.assertEqual(llvm_root.llvm_tool("clang++", self.pack, env), str(mine))

    def test_on_windows_the_tool_ends_in_exe(self):
        # Only the name of the system that llvm_root sees changes: pathlib asks os.name itself.
        mine = stub(self.pack, "llvm-ar.exe")
        windows = types.SimpleNamespace(
            name="nt", environ=os.environ, access=os.access, X_OK=os.X_OK
        )
        with mock.patch.object(llvm_root, "os", windows):
            self.assertEqual(
                llvm_root.llvm_tool("llvm-ar", self.pack, self.env), str(mine)
            )

    def test_a_root_without_the_tool_is_an_error_naming_it(self):
        env = {**self.env, "DELUGE_LLVM_ROOT": str(self.tmp / "none")}
        with self.assertRaises(SystemExit) as caught:
            llvm_root.llvm_tool("llvm-ar", self.pack, env)
        self.assertIn(str(self.tmp / "none" / "bin" / "llvm-ar"), str(caught.exception))

    def test_a_tool_missing_from_the_toolchain_is_an_error_naming_it(self):
        with self.assertRaises(SystemExit) as caught:
            llvm_root.llvm_tool("llvm-ar", self.pack, self.env)
        self.assertIn(str(self.pack / "llvm-ar"), str(caught.exception))


class HostCompilers(unittest.TestCase):
    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp_dir.name) / "llvm"

    def tearDown(self):
        self.tmp_dir.cleanup()

    def test_clang_from_path_without_a_root(self):
        self.assertEqual(
            llvm_root.host_compilers({}), {"CC": "clang", "CXX": "clang++"}
        )

    def test_the_root_s_clang_with_one(self):
        cc, cxx = stub(self.root / "bin", "clang"), stub(self.root / "bin", "clang++")
        stub(self.root / "bin", "clang-scan-deps")
        self.assertEqual(
            llvm_root.host_compilers({"DELUGE_LLVM_ROOT": str(self.root)}),
            {"CC": str(cc), "CXX": str(cxx)},
        )

    def test_a_root_without_clang_scan_deps_is_an_error(self):
        stub(self.root / "bin", "clang"), stub(self.root / "bin", "clang++")
        with self.assertRaises(SystemExit):
            llvm_root.host_compilers({"DELUGE_LLVM_ROOT": str(self.root)})

    def test_a_root_without_clang_is_an_error(self):
        with self.assertRaises(SystemExit):
            llvm_root.host_compilers({"DELUGE_LLVM_ROOT": str(self.root)})


class HostTool(unittest.TestCase):
    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp_dir.name) / "llvm"

    def tearDown(self):
        self.tmp_dir.cleanup()

    def test_the_name_on_path_without_a_root(self):
        self.assertEqual(llvm_root.host_tool("llvm-cov", {}), "llvm-cov")

    def test_the_root_s_tool_with_one(self):
        cov = stub(self.root / "bin", "llvm-cov")
        self.assertEqual(
            llvm_root.host_tool("llvm-cov", {"DELUGE_LLVM_ROOT": str(self.root)}),
            str(cov),
        )

    def test_a_root_without_the_tool_is_an_error(self):
        with self.assertRaises(SystemExit):
            llvm_root.host_tool("llvm-profdata", {"DELUGE_LLVM_ROOT": str(self.root)})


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


class LinkerThreads(unittest.TestCase):
    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.clangxx = stub(Path(self.tmp_dir.name), "clang++")

    def tearDown(self):
        self.tmp_dir.cleanup()

    def flags(self, version: str) -> list[str]:
        self.clangxx.write_text(f"#!/bin/sh\necho '{version}'\n")
        return llvm_root.linker_thread_flags(str(self.clangxx))

    def test_an_lld_before_24_links_with_one_thread(self):
        for version in ("9.0.1", "23.1.0", "23.1.7"):
            with self.subTest(version):
                self.assertIn("-Wl,--threads=1", self.flags(version))

    def test_thinlto_keeps_its_own_threads(self):
        self.assertIn("-Wl,--thinlto-jobs=0", self.flags("23.1.0"))

    def test_from_24_on_nothing_is_limited(self):
        for version in ("24.0.0git", "24.1.0", "100.0.0"):
            with self.subTest(version):
                self.assertEqual(self.flags(version), [])


if __name__ == "__main__":
    unittest.main()
