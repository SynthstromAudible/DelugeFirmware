# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for `dbt build --robin`: which Robin it runs, with what, and what it refuses."""

from __future__ import annotations

import contextlib
import importlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).parent))
import robin_build

task_build = importlib.import_module("task-build")


@unittest.skipIf(os.name == "nt", "the stand-in for Robin is a shell script")
class Building(unittest.TestCase):
    """With stand-ins for Robin and robin/image.py that write down their arguments."""

    def setUp(self):
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp_dir.name) / "checkout"
        self.log = self.root / "log"
        (self.root / "robin").mkdir(parents=True)
        (self.root / "robin/VERSION").write_text("abc123\n")
        (self.root / "robin/image.py").write_text(
            "import sys\nopen('log', 'a').write(' '.join(['image', *sys.argv[1:]]) + '\\n')\n"
        )
        self.robin = self.program("bin", "robin")

    def tearDown(self):
        self.tmp_dir.cleanup()

    def program(self, folder: str, name: str, status: int = 0) -> Path:
        path = Path(self.tmp_dir.name) / folder / "robin"
        path.parent.mkdir(parents=True)
        path.write_text(f'#!/bin/sh\necho "{name} $*" >> log\nexit {status}\n')
        path.chmod(0o755)
        return path

    def build(self, config="Release", more=(), verbose=False, robin=None):
        env = {"PATH": f"{self.robin.parent}:/usr/bin:/bin"}
        if robin:
            env["DELUGE_ROBIN"] = str(robin)
        status = robin_build.build(self.root, config, list(more), verbose, env)
        said = self.log.read_text().splitlines() if self.log.is_file() else []
        return status, said

    def test_it_compiles_and_then_links(self):
        self.assertEqual(
            self.build(), (0, ["robin build firmware:app", "image firmware"])
        )

    def test_the_development_build(self):
        self.assertEqual(
            self.build("RelWithDebInfo"),
            (0, ["robin build firmware-dev:app", "image firmware-dev"]),
        )

    def test_more_arguments_and_verbose_reach_cargo(self):
        _, said = self.build(more=["--features", "x"], verbose=True)
        self.assertEqual(
            said,
            [
                "robin build firmware:app --verbose",
                "image firmware -- --verbose --features x",
            ],
        )

    def test_the_variable_names_another_robin(self):
        _, said = self.build(robin=self.program("mine", "my-robin"))
        self.assertEqual(said[0], "my-robin build firmware:app")

    def test_one_that_cargo_installed_need_not_be_on_the_path(self):
        installed = self.program("home/.cargo/bin", "installed")
        env = {"PATH": "/usr/bin:/bin", "HOME": str(installed.parents[2])}
        self.assertEqual(robin_build.program(self.root, env), str(installed))

    def test_nothing_is_linked_after_a_failure(self):
        status, said = self.build(robin=self.program("bad", "bad-robin", 3))
        self.assertEqual((status, said), (3, ["bad-robin build firmware:app"]))

    def test_without_robin_it_says_how_to_get_the_version_needed(self):
        with self.assertRaises(SystemExit) as stopped:
            robin_build.program(self.root, {"PATH": "/nowhere", "HOME": "/nowhere"})
        self.assertIn("cargo install", str(stopped.exception))
        self.assertIn("--rev abc123", str(stopped.exception))

    def test_a_variable_that_names_nothing_is_an_error(self):
        with self.assertRaises(SystemExit) as stopped:
            self.build(robin="/nowhere/robin")
        self.assertIn("DELUGE_ROBIN", str(stopped.exception))


class Arguments(unittest.TestCase):
    def refused(self, *argv: str) -> str:
        said = io.StringIO()
        with (
            contextlib.redirect_stderr(said),
            mock.patch.object(robin_build, "build", side_effect=AssertionError),
            self.assertRaises(SystemExit),
        ):
            task_build.main(["--robin", *argv])
        return said.getvalue()

    def test_what_robin_does_not_do_is_refused(self):
        self.assertIn("--clean-first", self.refused("--clean-first"))
        self.assertIn("--clippy", self.refused("--clippy"))
        self.assertIn("robin build firmware-debug:app", self.refused("debug"))

    def test_robin_builds_without_cmake(self):
        before = Path.cwd()
        self.addCleanup(os.chdir, before)
        with (
            mock.patch.object(robin_build, "build", return_value=0) as build,
            mock.patch.object(task_build.util, "run", side_effect=AssertionError),
        ):
            status = task_build.main(["relwithdebinfo", "--robin", "--features", "x"])
        self.assertEqual(status, 0)
        self.assertEqual(
            build.call_args.args[1:4], ("RelWithDebInfo", ["--features", "x"], False)
        )


if __name__ == "__main__":
    unittest.main()
