# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for check_shape.py: the principle-3 checks counted per file against a baseline that only falls.

Gate gates-selftest:
    the shape gate counts each check once per finding, holds a file to its baseline row per check, allows a new file
    none, fails a file clang-tidy could not parse, carries a renamed file's rows, and never raises a row or writes one
    for a clean library
"""

from __future__ import annotations

import contextlib
import io
import subprocess
import unittest
from unittest import mock

import check_shape as cs
import tidy_scope as ts
from test_check_layers import TABLE, Repo

NAMING = "readability-identifier-naming"
HOUSE = "house-enumerator-case"
LOUD_ENUM = "enum class S { CONTINUE, TAIL };\n"
ARRAYS = "modernize-avoid-c-arrays"


def f(file: str, check: str, line: int = 1) -> ts.Finding:
    return ts.Finding(file, line, check, "m")


class Counting(unittest.TestCase):
    def test_counts_per_file_and_check(self):
        self.assertEqual(
            cs.shape_counts([f("a.h", NAMING), f("a.h", NAMING), f("a.h", ARRAYS)]),
            {("a.h", NAMING): 2, ("a.h", ARRAYS): 1},
        )

    def test_an_aliased_check_counts_once_under_its_configured_name(self):
        self.assertEqual(
            cs.shape_counts(
                [f("a.h", "cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays")]
            ),
            {("a.h", ARRAYS): 1},
        )

    def test_a_check_outside_the_five_is_not_counted(self):
        self.assertEqual(cs.shape_counts([f("a.h", "modernize-use-nodiscard")]), {})

    def test_house_counts_count_all_caps_enumerators_per_file(self):
        repo = Repo()
        try:
            repo.plant("src/lib/a.h", LOUD_ENUM)
            repo.plant("src/lib/b.h", "enum class Fine { Quiet };\n")
            self.assertEqual(
                cs.house_counts(repo.root, ["src/lib/a.h", "src/lib/b.h"]),
                {("src/lib/a.h", HOUSE): 2},
            )
        finally:
            repo.close()


class Comparing(unittest.TestCase):
    def test_at_the_baseline_passes(self):
        self.assertEqual(
            cs.problems({("a.h", NAMING): 2}, {("a.h", NAMING): 2}, {"a.h"}), []
        )

    def test_above_the_baseline_fails_naming_file_check_and_counts(self):
        [message] = cs.problems({("a.h", NAMING): 3}, {("a.h", NAMING): 2}, {"a.h"})
        for part in ("a.h", NAMING, "3", "2"):
            self.assertIn(part, message)

    def test_a_new_file_allows_none(self):
        self.assertEqual(len(cs.problems({("new.h", ARRAYS): 1}, {}, {"new.h"})), 1)

    def test_one_check_cannot_pay_for_another(self):
        self.assertEqual(
            len(cs.problems({("a.h", ARRAYS): 1}, {("a.h", NAMING): 5}, {"a.h"})), 1
        )

    def test_rows_of_unchecked_files_are_ignored(self):
        self.assertEqual(cs.problems({}, {("other.h", NAMING): 9}, {"a.h"}), [])

    def test_a_clean_librarys_file_allows_none_whatever_its_rows(self):
        found = cs.problems(
            {("a.h", NAMING): 1}, {("a.h", NAMING): 1}, {"a.h"}, clean={"a.h"}
        )
        self.assertEqual(len(found), 1)

    def test_a_file_with_no_rows_names_the_rename_recovery(self):
        [message] = cs.problems({("moved.h", NAMING): 1}, {}, {"moved.h"})
        self.assertIn("--all --update", message)

    def test_a_file_with_rows_does_not(self):
        [message] = cs.problems({("a.h", NAMING): 2}, {("a.h", NAMING): 1}, {"a.h"})
        self.assertNotIn("--all --update", message)


class Updating(unittest.TestCase):
    def test_lowers_a_row_and_drops_a_zero(self):
        new, refused = cs.updated(
            {("a.h", NAMING): 1}, {("a.h", NAMING): 3, ("a.h", ARRAYS): 2}, {}, set()
        )
        self.assertEqual((new, refused), ({("a.h", NAMING): 1}, []))

    def test_refuses_to_raise_a_row(self):
        _, refused = cs.updated({("a.h", NAMING): 4}, {("a.h", NAMING): 3}, {}, set())
        self.assertEqual(len(refused), 1)

    def test_refuses_a_new_file_with_findings(self):
        _, refused = cs.updated(
            {("a.h", NAMING): 1, ("new.h", ARRAYS): 1}, {("a.h", NAMING): 1}, {}, set()
        )
        self.assertEqual(len(refused), 1)
        self.assertIn("new.h", refused[0])

    def test_records_everything_on_a_first_recording(self):
        counts = {("a.h", NAMING): 2, ("b.h", ARRAYS): 1}
        self.assertEqual(cs.updated(counts, {}, {}, set(), first=True), (counts, []))

    def test_an_empty_baseline_is_not_a_first_recording(self):
        _, refused = cs.updated({("a.h", NAMING): 1}, {}, {}, set())
        self.assertEqual(len(refused), 1)

    def test_carries_a_renamed_files_rows(self):
        new, refused = cs.updated(
            {("b.h", NAMING): 2}, {("a.h", NAMING): 2}, {"b.h": "a.h"}, set()
        )
        self.assertEqual((new, refused), ({("b.h", NAMING): 2}, []))

    def test_a_renamed_file_may_not_gain_findings(self):
        _, refused = cs.updated(
            {("b.h", NAMING): 3}, {("a.h", NAMING): 2}, {"b.h": "a.h"}, set()
        )
        self.assertEqual(len(refused), 1)

    def test_refuses_any_row_in_a_clean_library(self):
        _, refused = cs.updated({("a.h", NAMING): 1}, {("a.h", NAMING): 1}, {}, {"a.h"})
        self.assertEqual(len(refused), 1)

    def test_drops_rows_of_deleted_files(self):
        new, refused = cs.updated({}, {("gone.h", NAMING): 2}, {}, set())
        self.assertEqual((new, refused), ({}, []))

    def test_adopt_records_a_new_house_checks_rows(self):
        new, refused = cs.updated(
            {("a.h", NAMING): 1, ("a.h", HOUSE): 3, ("b.h", HOUSE): 1},
            {("a.h", NAMING): 2},
            {},
            set(),
            adopt=HOUSE,
        )
        self.assertEqual(
            (new, refused),
            ({("a.h", NAMING): 1, ("a.h", HOUSE): 3, ("b.h", HOUSE): 1}, []),
        )

    def test_adopt_never_raises_another_checks_row(self):
        _, refused = cs.updated(
            {("a.h", NAMING): 3, ("a.h", HOUSE): 1},
            {("a.h", NAMING): 2},
            {},
            set(),
            adopt=HOUSE,
        )
        self.assertEqual(len(refused), 1)
        self.assertIn(NAMING, refused[0])

    def test_adopt_still_refuses_a_clean_library(self):
        _, refused = cs.updated({("a.h", HOUSE): 1}, {}, {}, {"a.h"}, adopt=HOUSE)
        self.assertEqual(len(refused), 1)


class CommandLine(unittest.TestCase):
    def setUp(self):
        self.repo = Repo(
            TABLE.replace(
                'prefix = "lib/inner/"', 'prefix = "lib/inner/"\nclean = true'
            )
        )
        self.repo.plant("src/lib/a.h", "\n")
        self.baseline = self.repo.root / "scripts" / "tidy_baseline.txt"
        self.called: list[str] = []

    def tearDown(self):
        self.repo.close()

    def run_main(self, *args: str, findings=(), errors=()) -> int:
        def run(path: str):
            self.called.append(path)
            return [x for x in findings if x.file == path], list(errors)

        with (
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            return cs.main(["--repo", str(self.repo.root), *args], run=run)

    def test_at_the_baseline_passes(self):
        self.baseline.write_text(f"# header\nsrc/lib/a.h\t{NAMING}\t1\n")
        self.assertEqual(
            self.run_main("src/lib/a.h", findings=[f("src/lib/a.h", NAMING)]), 0
        )

    def test_above_the_baseline_fails(self):
        self.baseline.write_text("# header\n")
        self.assertEqual(
            self.run_main("src/lib/a.h", findings=[f("src/lib/a.h", NAMING)]), 1
        )

    def test_an_unparsed_file_fails_even_with_no_findings(self):
        self.baseline.write_text("# header\n")
        self.assertEqual(
            self.run_main("src/lib/a.h", errors=["a.h:1:1: error: file not found"]), 1
        )

    def test_out_of_scope_files_are_skipped(self):
        self.repo.plant("src/deluge/x.cpp", "\n")
        self.assertEqual(self.run_main("src/deluge/x.cpp"), 0)
        self.assertEqual(self.called, [])

    def test_all_checks_every_file_in_scope(self):
        self.repo.plant("src/lib/b.cpp", "\n")
        self.baseline.write_text("# header\n")
        self.assertEqual(self.run_main("--all"), 0)
        self.assertEqual(sorted(self.called), ["src/lib/a.h", "src/lib/b.cpp"])

    def test_all_with_update_writes_the_first_baseline(self):
        self.assertEqual(
            self.run_main("--all", "--update", findings=[f("src/lib/a.h", NAMING)]), 0
        )
        self.assertIn(f"src/lib/a.h\t{NAMING}\t1", self.baseline.read_text())

    def test_update_onto_a_header_only_baseline_refuses_new_findings(self):
        self.baseline.write_text("# header\n")
        rc = self.run_main("--all", "--update", findings=[f("src/lib/a.h", NAMING)])
        self.assertEqual(rc, 1)
        self.assertNotIn("src/lib/a.h", self.baseline.read_text())

    def test_a_row_for_a_deleted_file_fails(self):
        self.baseline.write_text(f"# header\nsrc/lib/gone.h\t{NAMING}\t2\n")
        self.assertEqual(self.run_main("src/lib/a.h"), 1)

    def test_prune_drops_rows_of_deleted_files_without_running_clang_tidy(self):
        self.baseline.write_text(
            f"# header\nsrc/lib/a.h\t{NAMING}\t1\nsrc/lib/gone.h\t{NAMING}\t2\n"
        )
        self.assertEqual(self.run_main("--prune"), 0)
        self.assertEqual(self.called, [])
        text = self.baseline.read_text()
        self.assertIn("src/lib/a.h", text)
        self.assertNotIn("gone.h", text)

    def test_update_refuses_a_row_in_a_clean_library(self):
        self.repo.plant("src/lib/inner/c.h", "\n")
        self.baseline.write_text(f"# header\nsrc/lib/a.h\t{NAMING}\t1\n")
        rc = self.run_main(
            "--all",
            "--update",
            findings=[f("src/lib/a.h", NAMING), f("src/lib/inner/c.h", NAMING)],
        )
        self.assertEqual(rc, 1)
        self.assertNotIn("inner", self.baseline.read_text())

    def mark_lib_directory_clean(self) -> None:
        table = self.repo.root / "scripts" / "layers.toml"
        table.write_text(
            table.read_text().replace(
                'target = "src/lib"', 'target = "src/lib"\nclean = true'
            )
        )

    def test_a_clean_directorys_file_allows_none_whatever_its_rows(self):
        self.mark_lib_directory_clean()
        self.baseline.write_text(f"# header\nsrc/lib/a.h\t{NAMING}\t1\n")
        self.assertEqual(
            self.run_main("src/lib/a.h", findings=[f("src/lib/a.h", NAMING)]), 1
        )

    def test_update_refuses_a_row_in_a_clean_directory(self):
        self.mark_lib_directory_clean()
        self.baseline.write_text(f"# header\nsrc/lib/a.h\t{NAMING}\t1\n")
        rc = self.run_main("--all", "--update", findings=[f("src/lib/a.h", NAMING)])
        self.assertEqual(rc, 1)

    def test_update_needs_all(self):
        self.assertEqual(self.run_main("src/lib/a.h", "--update"), 2)

    def run_main_output(self, *args: str) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            rc = cs.main(
                ["--repo", str(self.repo.root), *args], run=lambda path: ([], [])
            )
        return rc, out.getvalue()

    def test_an_all_caps_enumerator_fails_with_no_row(self):
        self.repo.plant("src/lib/a.h", LOUD_ENUM)
        self.baseline.write_text("# header\n")
        rc, out = self.run_main_output("src/lib/a.h")
        self.assertEqual(rc, 1)
        self.assertIn(f"{HOUSE} count 2 > baseline 0", out)

    def test_list_prints_house_counts(self):
        self.repo.plant("src/lib/a.h", LOUD_ENUM)
        self.baseline.write_text("# header\n")
        rc, out = self.run_main_output("--all", "--list")
        self.assertEqual(rc, 0)
        self.assertIn(f"src/lib/a.h\t{HOUSE}\t2", out)

    def test_adopt_refuses_a_check_that_already_has_rows(self):
        self.baseline.write_text(f"# header\nsrc/lib/a.h\t{HOUSE}\t1\n")
        rc, out = self.run_main_output("--all", "--update", "--adopt", HOUSE)
        self.assertEqual(rc, 2)
        self.assertIn(HOUSE, out)
        self.assertIn("already", out)

    def test_adopt_refuses_an_adopted_check_even_with_no_rows(self):
        self.baseline.write_text("# header\n")
        rc, out = self.run_main_output("--all", "--update", "--adopt", HOUSE)
        self.assertEqual(rc, 2)
        self.assertIn("adopted", out)

    def test_adopt_writes_a_new_house_checks_rows(self):
        self.repo.plant("src/lib/a.h", LOUD_ENUM)
        self.baseline.write_text("# header\n")
        with mock.patch.object(cs, "ADOPTED_CHECKS", frozenset()):
            rc, _ = self.run_main_output("--all", "--update", "--adopt", HOUSE)
        self.assertEqual(rc, 0)
        self.assertIn(f"src/lib/a.h\t{HOUSE}\t2", self.baseline.read_text())

    def test_adopt_refuses_a_clang_tidy_check(self):
        self.baseline.write_text("# header\n")
        rc, _ = self.run_main_output("--all", "--update", "--adopt", NAMING)
        self.assertEqual(rc, 2)

    def test_adopt_needs_all_and_update(self):
        self.baseline.write_text("# header\n")
        self.assertEqual(self.run_main_output("--all", "--adopt", HOUSE)[0], 2)
        self.assertEqual(self.run_main_output("--update", "--adopt", HOUSE)[0], 2)


class Runner(unittest.TestCase):
    """default_runner(): every checked file's modules are built before any file is judged, as the tidy and includes
    gates build theirs; a build during the parallel pass would rewrite a module another file's clang-tidy is reading."""

    def test_every_files_modules_are_built_before_the_first_is_judged(self):
        events = []

        def inputs(repo, config, database, path):
            events.append(("inputs", path))
            return mock.Mock(entry={"file": path})

        def build(entries):
            events.append(("build", [e["file"] for e in entries]))

        def judge(repo, path, *args, **kwargs):
            events.append(("judge", path))
            return mock.Mock(output="")

        with contextlib.ExitStack() as stack:
            for name, value in [
                ("current_database", mock.Mock(return_value=[])),
                ("version_problem", mock.Mock(return_value=None)),
                ("tidy_binary", mock.Mock(return_value="clang-tidy")),
                ("build_compiler", mock.Mock(return_value="cc")),
                ("staged_tree", mock.Mock(return_value=None)),
                ("shared_inputs", inputs),
                ("build_modules", mock.Mock(side_effect=build, return_value=None)),
                ("shared_pass", judge),
            ]:
                stack.enter_context(mock.patch.object(cs, name, value))
            run = cs.default_runner(cs.REPO, None, ["a.h", "b.cpp"])
            run("a.h")
            run("b.cpp")
        self.assertEqual(
            events,
            # A borrowed entry's flags name the modules built when they are read: each file's are read again once the
            # build has made them.
            [
                ("inputs", "a.h"),
                ("inputs", "b.cpp"),
                ("build", ["a.h", "b.cpp"]),
                ("inputs", "a.h"),
                ("judge", "a.h"),
                ("inputs", "b.cpp"),
                ("judge", "b.cpp"),
            ],
        )

    def test_a_failed_build_is_why_the_gate_cannot_run(self):
        with contextlib.ExitStack() as stack:
            for name, value in [
                ("current_database", mock.Mock(return_value=[])),
                ("version_problem", mock.Mock(return_value=None)),
                ("tidy_binary", mock.Mock(return_value="clang-tidy")),
                ("build_compiler", mock.Mock(return_value="cc")),
                ("shared_inputs", mock.Mock(return_value=mock.Mock(entry={}))),
                ("build_modules", mock.Mock(return_value="ninja failed")),
            ]:
                stack.enter_context(mock.patch.object(cs, name, value))
            runner = cs.default_runner(cs.REPO, None, ["a.h"])
        self.assertEqual(runner, "check_shape: ninja failed")


class Renames(unittest.TestCase):
    def test_staged_renames_reads_git(self):
        repo = Repo()
        try:
            root = str(repo.root)
            repo.plant("src/lib/a.h", "".join(f"int line_{i};\n" for i in range(40)))
            git = lambda *a: subprocess.run(
                ["git", "-C", root, *a], check=True, capture_output=True
            )
            git("init", "-q")
            git("-c", "user.name=t", "-c", "user.email=t@t", "add", ".")
            git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "base")
            git("mv", "src/lib/a.h", "src/lib/b.h")
            self.assertEqual(
                cs.staged_renames(repo.root), {"src/lib/b.h": "src/lib/a.h"}
            )
        finally:
            repo.close()


if __name__ == "__main__":
    unittest.main()
