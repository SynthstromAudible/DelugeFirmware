"""Tests for relpath_launcher.py: one compile command, independent of where the checkout is.

Gate relpath-launcher-selftest:
    a compile command from two checkouts of one commit rewrites to the same command, a path outside the checkout or in
    its toolchain stays absolute, a module scan and a missing sccache pass through, and an existing
    CCC_OVERRIDE_OPTIONS is kept
"""

from __future__ import annotations

import os
import stat
import tempfile
import unittest
from pathlib import Path

import relpath_launcher as rl

TOOLCHAIN = "/opt/deluge-toolchain/v30"


def device_compile(root: str) -> list[str]:
    """A device compile's shape (build/compile_commands.json), its paths under @p root."""
    return [
        "/opt/llvm/bin/clang++",
        f"--sysroot={TOOLCHAIN}/llvm-runtimes",
        f"-I{root}/build/src/deluge",
        f"-I{root}/src/ui/scenes/../../deluge",
        "-isystem",
        f"{root}/build/_deps/etl-src/include",
        f"-isystem{root}/lib/argon/include",
        "-iquote",
        root,
        f"-include{root}/build/std_module/prelude.h",
        f"-fmacro-prefix-map={root}/=",
        f"-fmacro-prefix-map={TOOLCHAIN}/=toolchain/",
        "-DDELUGE_BUILD=1",
        "@src/deluge/CMakeFiles/deluge_app.dir/x.cpp.o.modmap",
        f"-fprofile-list={root}/build/profile.list",
        "-o",
        "src/deluge/CMakeFiles/deluge_app.dir/x.cpp.o",
        "-c",
        f"{root}/src/deluge/x.cpp",
    ]


class Rewrite(unittest.TestCase):
    def test_two_checkouts_send_the_same_command(self):
        a = rl.rewrite(device_compile("/w/a"), "/w/a/build", "/w/a")
        b = rl.rewrite(
            device_compile("/elsewhere/worktrees/b"),
            "/elsewhere/worktrees/b/build",
            "/elsewhere/worktrees/b",
        )
        self.assertEqual(a, b)

    def test_each_form_becomes_relative(self):
        out = rl.rewrite(device_compile("/w/a"), "/w/a/build", "/w/a")
        self.assertEqual(out[:2], ["/opt/llvm/bin/clang++", "-ffile-compilation-dir=."])
        for expected in (
            "-Isrc/deluge",
            "-I../src/deluge",
            "_deps/etl-src/include",
            "-isystem../lib/argon/include",
            "-includestd_module/prelude.h",
            "-fmacro-prefix-map=../=",
            "-fprofile-list=profile.list",
            "../src/deluge/x.cpp",
        ):
            self.assertIn(expected, out)
        self.assertEqual(out[out.index("-iquote") + 1], "..")

    def test_paths_outside_the_checkout_and_defines_stay(self):
        out = rl.rewrite(device_compile("/w/a"), "/w/a/build", "/w/a")
        self.assertIn(f"--sysroot={TOOLCHAIN}/llvm-runtimes", out)
        self.assertIn(f"-fmacro-prefix-map={TOOLCHAIN}/=toolchain/", out)
        self.assertIn("-DDELUGE_BUILD=1", out)
        self.assertIn("@src/deluge/CMakeFiles/deluge_app.dir/x.cpp.o.modmap", out)

    def test_the_checkouts_own_toolchain_stays_absolute(self):
        # The main checkout holds the toolchain every worktree compiles with, by this same absolute path.
        root = "/w/main"
        out = rl.rewrite(
            ["clang++", f"--sysroot={root}/toolchain/v30/runtimes", f"-I{root}/src"],
            f"{root}/build",
            root,
        )
        self.assertEqual(
            out,
            [
                "clang++",
                "-ffile-compilation-dir=.",
                f"--sysroot={root}/toolchain/v30/runtimes",
                "-I../src",
            ],
        )


class Plan(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name) / "checkout"
        self.build = self.root / "build"
        self.build.mkdir(parents=True)
        (self.root / ".git").write_text(
            "gitdir: elsewhere\n"
        )  # a worktree's .git is a file
        self.bin = Path(self._tmp.name) / "bin"
        self.bin.mkdir()

    def tearDown(self):
        self._tmp.cleanup()

    def env(self, with_sccache: bool, **extra: str) -> dict[str, str]:
        if with_sccache:
            program = self.bin / "sccache"
            program.write_text("#!/bin/sh\n")
            program.chmod(program.stat().st_mode | stat.S_IXUSR)
        return {"PATH": str(self.bin), **extra}

    def test_a_compile_runs_through_sccache_with_the_module_flag(self):
        command, env = rl.plan(
            ["sccache", "clang++", "-c", f"{self.root}/src/a.cpp"],
            str(self.build),
            self.env(True),
        )
        self.assertEqual(
            command,
            ["sccache", "clang++", "-ffile-compilation-dir=.", "-c", "../src/a.cpp"],
        )
        self.assertEqual(
            env["CCC_OVERRIDE_OPTIONS"], "# +-Xclang +-fmodule-file-home-is-cwd"
        )
        self.assertEqual(env["SCCACHE_CLIENT_SIDE"], "1")

    def test_a_chosen_sccache_mode_is_kept(self):
        _, env = rl.plan(
            ["sccache", "clang++", "-c", "a.cpp"],
            str(self.build),
            self.env(True, SCCACHE_CLIENT_SIDE="0"),
        )
        self.assertEqual(env["SCCACHE_CLIENT_SIDE"], "0")

    def test_an_existing_override_is_kept(self):
        _, env = rl.plan(
            ["sccache", "clang++", "-c", "a.cpp"],
            str(self.build),
            self.env(True, CCC_OVERRIDE_OPTIONS="x+-g"),
        )
        self.assertEqual(
            env["CCC_OVERRIDE_OPTIONS"], "x+-g +-Xclang +-fmodule-file-home-is-cwd"
        )

    def test_a_module_scan_runs_as_written(self):
        args = [
            '"/opt/llvm/bin/clang-scan-deps"',
            "-format=p1689",
            "--",
            "clang++",
            f"{self.root}/src/m.cppm",
        ]
        command, env = rl.plan(["sccache", *args], str(self.build), self.env(True))
        self.assertEqual(command, ["/opt/llvm/bin/clang-scan-deps", *args[1:]])
        self.assertNotIn("CCC_OVERRIDE_OPTIONS", env)

    def test_without_sccache_the_compiler_runs_as_written_and_warns_once(self):
        args = ["clang++", "-c", f"{self.root}/src/a.cpp"]
        command, _ = rl.plan(["sccache", *args], str(self.build), self.env(False))
        self.assertEqual(command, args)
        self.assertTrue((self.build / rl.WARNED).exists())

    def test_outside_a_checkout_nothing_is_rewritten(self):
        outside = Path(self._tmp.name) / "loose"
        outside.mkdir()
        command, _ = rl.plan(
            ["sccache", "clang++", "-c", "/x/a.cpp"], str(outside), self.env(True)
        )
        self.assertEqual(command, ["sccache", "clang++", "-c", "/x/a.cpp"])


if __name__ == "__main__":
    os.environ.pop("CCC_OVERRIDE_OPTIONS", None)
    unittest.main()
