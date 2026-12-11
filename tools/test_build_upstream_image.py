# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for build_upstream_image.py: the commands that build an upstream commit's firmware for delugemu.

Gate upstream-image-selftest:
    an upstream image is built in a worktree of its own, detached at the commit, by that commit's own dbt with this
    repository's toolchain, as a release build; the ELF it names is the release build's, copied where it was asked for
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import build_upstream_image as bui


class Commands(unittest.TestCase):
    def setUp(self):
        self.repo = Path("/repo")
        self.steps = bui.commands("9bdd98940", self.repo)

    def test_the_worktree_is_its_own_and_detached_at_the_commit(self):
        add = self.steps[0]
        self.assertEqual(
            add.argv,
            [
                "git",
                "-C",
                "/repo",
                "worktree",
                "add",
                "--detach",
                "/repo/.superpowers/wt/upstream-9bdd98940",
                "9bdd98940",
            ],
        )

    def test_its_submodules_are_checked_out_since_a_worktree_has_no_git_directory_for_dbt_to_sync(
        self,
    ):
        sync = self.steps[1]
        self.assertEqual(
            sync.argv,
            [
                "git",
                "-C",
                "/repo/.superpowers/wt/upstream-9bdd98940",
                "submodule",
                "update",
                "--init",
                "--depth",
                "1",
            ],
        )

    def test_the_build_is_the_commits_own_dbt_release_with_this_repos_toolchain(self):
        build = self.steps[2]
        self.assertEqual(build.argv, ["./dbt", "build", "release"])
        self.assertEqual(build.cwd, Path("/repo/.superpowers/wt/upstream-9bdd98940"))
        self.assertEqual(build.env, {"DBT_TOOLCHAIN_PATH": "/repo", "DBT_NO_SYNC": "1"})

    def test_another_toolchain_is_used_where_named(self):
        build = bui.commands("9bdd98940", self.repo, Path("/tc"))[2]
        self.assertEqual(build.env, {"DBT_TOOLCHAIN_PATH": "/tc", "DBT_NO_SYNC": "1"})

    def test_an_existing_worktree_is_built_again_not_added_again(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            (repo / ".superpowers/wt/upstream-9bdd98940").mkdir(parents=True)
            steps = bui.commands("9bdd98940", repo)
            self.assertEqual(
                [s.argv[:2] for s in steps], [["git", "-C"], ["./dbt", "build"]]
            )


class MainCheckout(unittest.TestCase):
    def test_a_linked_worktrees_main_checkout_is_its_common_dirs_parent(self):
        self.assertEqual(bui.main_checkout(Path("/repo/.git")), Path("/repo"))


class ReleaseElf(unittest.TestCase):
    def test_the_elf_is_the_release_builds_one(self):
        with tempfile.TemporaryDirectory() as tmp:
            release = Path(tmp) / "build/Release"
            release.mkdir(parents=True)
            (release / "deluge-v1_4_0-nightly-9bdd98940.elf").write_bytes(b"elf")
            (release / "deluge-v1_4_0-nightly-9bdd98940.bin").write_bytes(b"bin")
            self.assertEqual(
                bui.release_elf(Path(tmp)),
                release / "deluge-v1_4_0-nightly-9bdd98940.elf",
            )

    def test_no_elf_or_two_is_an_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            release = Path(tmp) / "build/Release"
            release.mkdir(parents=True)
            with self.assertRaises(bui.BuildError):
                bui.release_elf(Path(tmp))
            (release / "a.elf").write_bytes(b"")
            (release / "b.elf").write_bytes(b"")
            with self.assertRaises(bui.BuildError):
                bui.release_elf(Path(tmp))


if __name__ == "__main__":
    unittest.main()
