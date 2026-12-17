# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for cmake/deluge_llvm_tools.cmake: which LLVM tools the device build's toolchain file takes."""

from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MODULE = ROOT / "cmake" / "deluge_llvm_tools.cmake"
CMAKE = shutil.which("cmake")


def stub_bin(where: Path, *names: str) -> Path:
    where.mkdir(parents=True, exist_ok=True)
    for name in names:
        tool = where / name
        tool.write_text("#!/bin/sh\n")
        tool.chmod(0o755)
    return where


def find(tmp: Path, env: dict[str, str], body: str) -> subprocess.CompletedProcess[str]:
    driver = tmp / "driver.cmake"
    driver.write_text(f'include("{MODULE.as_posix()}")\n{body}\n')
    return subprocess.run(
        [CMAKE, "-P", str(driver)], capture_output=True, text=True, env=env, check=False
    )


@unittest.skipUnless(CMAKE, "needs cmake")
class FindingClang(unittest.TestCase):
    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.tmp = Path(self.tmp_dir.name)
        # The dbt toolchain's ATfE bin/, the default, and a PATH clang that must never be taken.
        self.pack_bin = stub_bin(self.tmp / "pack", "clang++")
        self.path_bin = stub_bin(self.tmp / "path", "clang++")
        self.env = {"PATH": str(self.path_bin)}

    def tearDown(self):
        self.tmp_dir.cleanup()

    def test_takes_the_toolchain_s_clang_without_a_root(self):
        r = find(
            self.tmp,
            self.env,
            f'deluge_find_llvm_tool(CXX clang++ "{self.pack_bin.as_posix()}")\nmessage("CXX=${{CXX}}")',
        )
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f"CXX={self.pack_bin / 'clang++'}", r.stderr)

    def test_a_toolchain_without_the_tool_fails_naming_where_it_looked(self):
        empty = stub_bin(self.tmp / "empty-pack")
        r = find(
            self.tmp,
            self.env,
            f'deluge_find_llvm_tool(CXX clang++ "{empty.as_posix()}")',
        )
        self.assertNotEqual(r.returncode, 0)
        self.assertIn(f"{empty} has no clang++", r.stderr)

    def test_takes_the_root_s_clang_over_the_toolchain_s(self):
        root = self.tmp / "llvm"
        stub_bin(root / "bin", "clang++")
        env = {**self.env, "DELUGE_LLVM_ROOT": str(root)}
        r = find(
            self.tmp,
            env,
            f'deluge_find_llvm_tool(CXX clang++ "{self.pack_bin.as_posix()}")\nmessage("CXX=${{CXX}}")',
        )
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f"CXX={root / 'bin' / 'clang++'}", r.stderr)

    def test_a_root_without_the_tool_fails_naming_where_it_looked(self):
        root = self.tmp / "empty"
        (root / "bin").mkdir(parents=True)
        env = {**self.env, "DELUGE_LLVM_ROOT": str(root)}
        r = find(
            self.tmp,
            env,
            f'deluge_find_llvm_tool(CXX clang++ "{self.pack_bin.as_posix()}")',
        )
        self.assertNotEqual(r.returncode, 0)
        self.assertIn(f"{root / 'bin'} has no clang++", r.stderr)

    def test_reports_the_deluge_dev_record(self):
        root = self.tmp / "llvm"
        stub_bin(root / "bin", "clang++")
        (root / "deluge-dev.txt").write_text(
            "base 0123456789abcdef0123 upstream/main\nalpha 1111\nbeta 2222\n"
        )
        env = {**self.env, "DELUGE_LLVM_ROOT": str(root)}
        r = find(
            self.tmp, env, f'deluge_report_llvm_root("{self.pack_bin.as_posix()}")'
        )
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f"LLVM tools: {root / 'bin'}", r.stdout)
        self.assertIn("deluge-dev: base 0123456789ab, 2 branches", r.stdout)

    def test_reports_the_toolchain_without_a_root(self):
        r = find(
            self.tmp, self.env, f'deluge_report_llvm_root("{self.pack_bin.as_posix()}")'
        )
        self.assertIn(f"LLVM tools: {self.pack_bin} (dbt toolchain)", r.stdout)


if __name__ == "__main__":
    unittest.main()
