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

    def test_no_tree_is_the_default_llvm(self):
        self.assertEqual(util.configured_runtimes(self.build), "llvm")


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


def arch_flags(toolchain_file: Path) -> list[str]:
    """The `set(ARCH_FLAGS ...)` list of the device toolchain file, one flag per entry."""
    text = toolchain_file.read_text()
    start = text.index("set(ARCH_FLAGS")
    body = text[start + len("set(ARCH_FLAGS") : text.index(")", start)]
    return body.split()


PACK_FLAGS = ROOT / "toolchain/current/llvm-runtimes/flags.txt"
GCC_SYSROOT = ROOT / "toolchain/current/arm-none-eabi-gcc"


class RuntimeFlags(unittest.TestCase):
    @unittest.skipUnless(
        PACK_FLAGS.is_file(), "the toolchain pack has no llvm-runtimes/"
    )
    def test_runtime_flags_match(self):
        """The pack builds its runtimes with the firmware's ARCH_FLAGS, then the section and ident flags; a firmware
        built with other target flags would link libraries made for another target."""
        built_with = [
            flag
            for flag in PACK_FLAGS.read_text().split()
            if flag not in {"-ffunction-sections", "-fdata-sections", "-fno-ident"}
        ]
        self.assertEqual(
            arch_flags(ROOT / "scripts/cmake/CMakeToolchainDelugeClang.cmake"),
            built_with,
        )

    def test_arch_flags_reads_the_list(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "toolchain.cmake"
            path.write_text(
                "set(OTHER x)\nset(ARCH_FLAGS\n  --target=a\n  -mthumb\n)\nset(Y z)\n"
            )
            self.assertEqual(arch_flags(path), ["--target=a", "-mthumb"])

    @unittest.skipUnless(
        PACK_FLAGS.is_file() and GCC_SYSROOT.is_dir(),
        "the toolchain pack has no llvm-runtimes/ or no arm-none-eabi-gcc/",
    )
    def test_shim_flags_carry_the_target_flags(self):
        """sample_convert's build script compiles a device shim with DELUGE_DEVICE_CXXFLAGS; a shim built for another
        target (one that may access memory unaligned, say) would disagree with the app it links into."""
        target = arch_flags(ROOT / "scripts/cmake/CMakeToolchainDelugeClang.cmake")
        for runtimes in ("llvm", "gnu"):
            flags = task_build.device_cxx_env(ROOT, "Release", runtimes)[
                "DELUGE_DEVICE_CXXFLAGS"
            ].split()
            with self.subTest(runtimes=runtimes):
                self.assertEqual([flag for flag in flags if flag in target], target)


if __name__ == "__main__":
    unittest.main()
