# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for check_moves.py: nothing leaves src/deluge by copy.

Gate gates-selftest:
    the move gate refuses a file moved or copied out of src/deluge, staged or spread over a branch's commits, and
    lets through a rewrite, a move between libraries, a file of module declarations and imports alone, and an allowed
    pair only
"""

from __future__ import annotations

import contextlib
import io
import subprocess
import unittest

import check_moves as cm
from test_check_layers import TABLE, Repo

BODY = "".join(
    f"int legacy_value_{i} = {i} * {i + 7};  // line {i} of the legacy file\n"
    for i in range(40)
)
UNRELATED = "".join(f"constexpr int kRewritten{i} = {i * 3};\n" for i in range(40))
LICENCE = (
    "/*\n"
    + "".join(
        f" * The licence's line {i}, which every source file opens with.\n"
        for i in range(14)
    )
    + " */\n"
)
UMBRELLA = (
    LICENCE
    + "\n/// @file\nexport module lib.a;\n\nexport import :b;\nexport import :c;\nimport std;\n"
)
TABLE_WITH_OTHER = TABLE + '\n[[directory]]\npath = "other"\ntarget = "src/other"\n'


class GitRepo(Repo):
    def __init__(self, table: str = TABLE_WITH_OTHER):
        super().__init__(table)
        self.git("init", "-q", "-b", "main")
        self.commit("scripts/layers.toml", None)

    def git(self, *args: str) -> str:
        return subprocess.run(
            [
                "git",
                "-c",
                "user.name=t",
                "-c",
                "user.email=t@t",
                "-C",
                str(self.root),
                *args,
            ],
            check=True,
            capture_output=True,
            text=True,
        ).stdout

    def mv(self, source: str, dest: str) -> None:
        (self.root / dest).parent.mkdir(parents=True, exist_ok=True)
        self.git("mv", source, dest)

    def stage(self, rel: str, text: str) -> None:
        self.plant(rel, text)
        self.git("add", rel)

    def commit(self, rel: str, text: str | None) -> None:
        if text is not None:
            self.plant(rel, text)
        self.git("add", rel)
        self.git("commit", "-qm", f"add {rel}")


class Staged(unittest.TestCase):
    def setUp(self):
        self.repo = GitRepo()

    def tearDown(self):
        self.repo.close()

    def run_main(self, *args: str) -> int:
        with (
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            return cm.main(["--repo", str(self.repo.root), *args])

    def test_a_moved_legacy_file_fails(self):
        self.repo.commit("src/deluge/a.cpp", BODY)
        self.repo.mv("src/deluge/a.cpp", "src/lib/a.cpp")
        self.assertEqual(self.run_main(), 1)

    def test_a_copy_whose_original_stays_fails(self):
        self.repo.commit("src/deluge/a.cpp", BODY)
        self.repo.stage("src/lib/a.cpp", BODY)
        self.assertEqual(self.run_main(), 1)

    def test_a_rewrite_below_the_threshold_passes(self):
        self.repo.commit("src/deluge/a.cpp", BODY)
        self.repo.git("rm", "-q", "src/deluge/a.cpp")
        self.repo.stage("src/lib/a.cpp", UNRELATED)
        self.assertEqual(self.run_main(), 0)

    def test_a_move_between_clean_libraries_passes(self):
        self.repo.commit("src/lib/a.cpp", BODY)
        self.repo.mv("src/lib/a.cpp", "src/other/a.cpp")
        self.assertEqual(self.run_main(), 0)

    def test_an_allowed_pair_passes_and_only_that_pair(self):
        allow = '\n[[moved]]\nfrom = "src/deluge/a.cpp"\nto = "src/lib/a.cpp"\nreason = "vendor file"\n'
        self.repo.commit("scripts/layers.toml", TABLE_WITH_OTHER + allow)
        self.repo.commit("src/deluge/a.cpp", BODY)
        self.repo.commit("src/deluge/b.cpp", BODY.replace("legacy", "older"))
        self.repo.mv("src/deluge/a.cpp", "src/lib/a.cpp")
        self.assertEqual(self.run_main(), 0)
        self.repo.mv("src/deluge/b.cpp", "src/lib/b.cpp")
        self.assertEqual(self.run_main(), 1)

    def test_a_file_of_module_declarations_and_imports_alone_passes(self):
        self.repo.commit("src/deluge/a.h", LICENCE + "\n#pragma once\n\nint a;\n")
        self.repo.stage("src/lib/a.cppm", UMBRELLA)
        self.assertEqual(self.run_main(), 0)

    def test_a_licenced_copy_with_code_still_fails(self):
        self.repo.commit("src/deluge/a.cpp", LICENCE + BODY)
        self.repo.stage("src/lib/a.cppm", LICENCE + "export module lib.a;\n" + BODY)
        self.assertEqual(self.run_main(), 1)

    def test_paths_with_spaces_parse(self):
        self.repo.commit("src/deluge/my file.cpp", BODY)
        self.repo.mv("src/deluge/my file.cpp", "src/lib/my file.cpp")
        [move] = cm.legacy_moves(
            cm.git_moves(self.repo.root, ["--cached"]), "src/deluge", set()
        )
        self.assertEqual(
            (move.source, move.dest), ("src/deluge/my file.cpp", "src/lib/my file.cpp")
        )

    def test_an_allow_row_without_a_reason_is_refused(self):
        table = self.repo.root / "scripts" / "layers.toml"
        table.write_text(
            TABLE_WITH_OTHER
            + '\n[[moved]]\nfrom = "src/deluge/a.cpp"\nto = "src/lib/a.cpp"\n'
        )
        with self.assertRaises(ValueError):
            cm.load_allowed(table)

    def test_an_inexact_copy_is_found_past_gits_rename_limit(self):
        self.repo.git("config", "diff.renameLimit", "1")
        for i in range(3):
            self.repo.commit(
                f"src/deluge/other_{i}.cpp", BODY.replace("legacy", f"other{i}")
            )
        self.repo.commit("src/deluge/a.cpp", BODY)
        for i in range(3):
            self.repo.stage(
                f"src/lib/new_{i}.cpp", UNRELATED.replace("kRewritten", f"kNew{i}_")
            )
        lines = BODY.splitlines(keepends=True)
        lines[:4] = [f"int reworded_{i} = 0;\n" for i in range(4)]
        self.repo.stage("src/lib/a.cpp", "".join(lines))
        self.assertEqual(self.run_main(), 1)

    def test_an_allow_row_without_a_to_is_refused(self):
        table = self.repo.root / "scripts" / "layers.toml"
        table.write_text(
            TABLE_WITH_OTHER
            + '\n[[moved]]\nfrom = "src/deluge/a.cpp"\nreason = "vendor"\n'
        )
        with self.assertRaises(ValueError):
            cm.load_allowed(table)

    def test_nothing_staged_passes(self):
        self.assertEqual(self.run_main(), 0)


class Branch(unittest.TestCase):
    def setUp(self):
        self.repo = GitRepo()

    def tearDown(self):
        self.repo.close()

    def test_a_copy_spread_over_two_commits_fails(self):
        self.repo.commit("src/deluge/a.cpp", BODY)
        self.repo.git("checkout", "-q", "-b", "feature")
        lines = BODY.splitlines(keepends=True)
        self.repo.commit("src/lib/a.cpp", "".join(lines[: len(lines) * 2 // 3]))
        self.repo.commit("src/lib/a.cpp", BODY)
        with (
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            rc = cm.main(["--repo", str(self.repo.root), "--branch", "main"])
        self.assertEqual(rc, 1)

    def test_a_branch_with_no_copy_passes(self):
        self.repo.commit("src/deluge/a.cpp", BODY)
        self.repo.git("checkout", "-q", "-b", "feature")
        self.repo.commit("src/lib/new.cpp", UNRELATED)
        with (
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            rc = cm.main(["--repo", str(self.repo.root), "--branch", "main"])
        self.assertEqual(rc, 0)


class SkippedDetection(unittest.TestCase):
    def test_gits_skip_warnings_are_skips(self):
        for warning in (
            "warning: exhaustive rename detection was skipped due to too many files.",
            "warning: you may want to set your diff.renameLimit variable to at least 1525 and retry the command.",
            "warning: only found copies from modified paths due to too many files.",
        ):
            self.assertTrue(cm.detection_skipped(warning), warning)

    def test_quiet_stderr_is_not(self):
        self.assertFalse(cm.detection_skipped(""))


class MissingBase(unittest.TestCase):
    def test_a_missing_base_exits_two_naming_it(self):
        repo = GitRepo()
        try:
            with (
                contextlib.redirect_stdout(io.StringIO()),
                contextlib.redirect_stderr(io.StringIO()) as err,
            ):
                rc = cm.main(["--repo", str(repo.root), "--branch", "nowhere"])
            self.assertEqual(rc, 2)
            self.assertIn("nowhere", err.getvalue())
        finally:
            repo.close()


class Reporting(unittest.TestCase):
    def test_a_failure_names_the_pair_and_the_similarity(self):
        repo = GitRepo()
        try:
            repo.commit("src/deluge/a.cpp", BODY)
            repo.mv("src/deluge/a.cpp", "src/lib/a.cpp")
            with (
                contextlib.redirect_stdout(io.StringIO()) as out,
                contextlib.redirect_stderr(io.StringIO()),
            ):
                cm.main(["--repo", str(repo.root)])
            self.assertIn(
                "src/lib/a.cpp: a 100% copy of src/deluge/a.cpp", out.getvalue()
            )
        finally:
            repo.close()


if __name__ == "__main__":
    unittest.main()
