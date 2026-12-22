"""Tests for cmake/compile_cache.cmake: each DELUGE_COMPILE_CACHE mode's build graph.

Gate compile-cache-selftest:
    ccache wraps each compile in ccache, off in nothing, -D wins over the environment, and sccache on stock CMake falls
    back to ccache when the environment asks for it and is refused when -D chooses it; with the CMake
    scripts/build/build_cmake_bmi.sh builds (when it is installed), sccache wraps every compile rule, module scans and
    module units included, in relpath_launcher.py
"""

from __future__ import annotations

import os
import re
import shutil
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
PATCHED = (
    Path(
        os.environ.get("DELUGE_CMAKE_BMI", Path.home() / ".local/opt/cmake-deluge-bmi")
    )
    / "bin/cmake"
)

PATCHED_ON_PATH = (
    "deluge-bmi"
    in subprocess.run(
        ["cmake", "--version"], capture_output=True, text=True, check=True
    ).stdout
)

PROJECT = """cmake_minimum_required(VERSION 3.30)
include({repo}/cmake/compile_cache.cmake)
project(probe CXX)
set(CMAKE_CXX_STANDARD 23)
add_library(m)
target_sources(m PUBLIC FILE_SET CXX_MODULES FILES m.cppm)
add_executable(e main.cpp)
target_link_libraries(e PRIVATE m)
"""


def clang() -> str | None:
    root = os.environ.get("DELUGE_LLVM_ROOT")
    if root and (Path(root) / "bin/clang++").exists():
        return str(Path(root) / "bin/clang++")
    return shutil.which("clang++")


@unittest.skipUnless(clang() and shutil.which("ninja"), "needs clang++ and ninja")
class Modes(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)
        source = self.tmp / "src"
        source.mkdir()
        (source / "CMakeLists.txt").write_text(PROJECT.format(repo=REPO))
        (source / "m.cppm").write_text(
            "export module m;\nexport int f() { return 1; }\n"
        )
        (source / "main.cpp").write_text("import m;\nint main() { return f(); }\n")
        self.bin = self.tmp / "bin"
        self.bin.mkdir()
        for name in ("ccache", "sccache"):  # stand-ins: configuring only looks them up
            program = self.bin / name
            program.write_text('#!/bin/sh\nexec "$@"\n')
            program.chmod(program.stat().st_mode | stat.S_IXUSR)

    def tearDown(self):
        self._tmp.cleanup()

    def configure(
        self, cmake: str, mode: str, explicit: str | None = None
    ) -> subprocess.CompletedProcess[str]:
        """Configures build-<mode> with the environment asking for @p mode, and -DDELUGE_COMPILE_CACHE=@p explicit."""
        env = {
            **os.environ,
            "PATH": f"{self.bin}:{os.environ['PATH']}",
            "DELUGE_COMPILE_CACHE": mode,
        }
        chosen = [f"-DDELUGE_COMPILE_CACHE={explicit}"] if explicit else []
        return subprocess.run(
            [
                cmake,
                "-S",
                str(self.tmp / "src"),
                "-B",
                str(self.tmp / f"build-{mode}"),
                "-G",
                "Ninja",
                f"-DCMAKE_CXX_COMPILER={clang()}",
                *chosen,
            ],
            env=env,
            capture_output=True,
            text=True,
            check=False,  # the refusals are what some tests check
        )

    def compile_commands(self, mode: str) -> list[str]:
        """Every compile and scan rule's command in the tree's build graph."""
        text = (self.tmp / f"build-{mode}" / "CMakeFiles/rules.ninja").read_text()
        rules = re.findall(r"^rule (\S+)\n((?:  .*\n)*)", text, re.MULTILINE)
        return [
            re.search(r"^  command = (.*)$", body, re.MULTILINE).group(1)
            for name, body in rules
            if re.match(r"CXX_(COMPILER|SCAN|MODULE)", name) and "command =" in body
        ]

    def test_ccache_wraps_each_compile(self):
        result = self.configure("cmake", "ccache")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Compile cache: ccache", result.stdout)
        build = (self.tmp / "build-ccache" / "build.ninja").read_text()
        self.assertIn(f"{self.bin}/ccache", build)
        self.assertNotIn("relpath_launcher", build)

    def test_off_wraps_nothing(self):
        result = self.configure("cmake", "off")
        self.assertEqual(result.returncode, 0, result.stderr)
        build = (self.tmp / "build-off" / "build.ninja").read_text()
        self.assertNotIn("ccache", build)

    def test_an_unknown_mode_is_refused(self):
        result = self.configure("cmake", "distcc")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("choose ccache, sccache or off", result.stderr)

    @unittest.skipIf(PATCHED_ON_PATH, "the CMake on the PATH is the patched one")
    def test_sccache_asked_by_the_environment_falls_back_to_ccache_on_stock_cmake(self):
        result = self.configure("cmake", "sccache")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("build_cmake_bmi.sh", result.stderr)
        self.assertIn("Compile cache: ccache", result.stdout)

    @unittest.skipIf(PATCHED_ON_PATH, "the CMake on the PATH is the patched one")
    def test_sccache_chosen_by_d_refuses_stock_cmake(self):
        result = self.configure("cmake", "sccache", explicit="sccache")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("build_cmake_bmi.sh", result.stderr)

    def test_d_wins_over_the_environment(self):
        result = self.configure("cmake", "sccache", explicit="off")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Compile cache: off", result.stdout)

    @unittest.skipUnless(
        PATCHED.exists(), "the CMake build_cmake_bmi.sh builds is not installed"
    )
    def test_sccache_wraps_every_compile_rule_in_the_launcher(self):
        result = self.configure(str(PATCHED), "sccache")
        self.assertEqual(result.returncode, 0, result.stderr)
        commands = self.compile_commands("sccache")
        self.assertTrue(
            any("SCAN" in c or "scan-deps" in c for c in commands), commands
        )
        for command in commands:
            self.assertIn(f"relpath_launcher.py {self.bin}/sccache", command)


if __name__ == "__main__":
    unittest.main()
