# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for rename_enumerators.py: an enumerator rename driven by the compiler's errors.

Gate gates-selftest:
    the rename tool fixes only the errors about the enum it renames and only the names in its map, once per place,
    and refuses a place whose text is not the name it replaces, leaving every file untouched
"""

from __future__ import annotations

import contextlib
import io
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import rename_enumerators
from rename_enumerators import Fix, apply, fixes, main

E = "deluge::plugin::Status"


class Parsing(unittest.TestCase):
    def test_a_no_member_error_for_the_enum_is_a_fix(self):
        out = "src/a.cpp:12:28: error: no member named 'CONTINUE' in 'deluge::plugin::Status'\n"
        self.assertEqual(
            fixes(out, E, {"CONTINUE": "Continue"}),
            [Fix("src/a.cpp", 12, 28, "CONTINUE", "Continue")],
        )

    def test_a_did_you_mean_suffix_still_parses(self):
        out = "src/a.cpp:3:9: error: no member named 'TAIL' in 'deluge::plugin::Status'; did you mean 'Tail'?\n"
        self.assertEqual(
            fixes(out, E, {"TAIL": "Tail"}), [Fix("src/a.cpp", 3, 9, "TAIL", "Tail")]
        )

    def test_another_enums_error_is_not_ours(self):
        out = "src/a.cpp:3:9: error: no member named 'SLOT' in 'deluge::ui::controls::Physical::Kind'\n"
        self.assertEqual(
            fixes(out, "deluge::ui::controls::Logical::Kind", {"SLOT": "Slot"}), []
        )

    def test_a_name_outside_the_map_is_not_a_fix(self):
        out = "src/a.cpp:3:9: error: no member named 'OTHER' in 'deluge::plugin::Status'\n"
        self.assertEqual(fixes(out, E, {"TAIL": "Tail"}), [])

    def test_repeated_errors_give_one_fix(self):
        line = (
            "src/a.h:3:9: error: no member named 'TAIL' in 'deluge::plugin::Status'\n"
        )
        self.assertEqual(len(fixes(line * 2, E, {"TAIL": "Tail"})), 1)

    def test_a_relative_path_is_read_from_the_build_tree(self):
        out = "../../src/a.cpp:3:9: error: no member named 'TAIL' in 'deluge::plugin::Status'\n"
        self.assertEqual(
            fixes(out, E, {"TAIL": "Tail"}, base="build/test-host"),
            [Fix("src/a.cpp", 3, 9, "TAIL", "Tail")],
        )

    def test_one_place_seen_from_two_trees_is_one_fix(self):
        a = "../src/a.h:3:9: error: no member named 'TAIL' in 'deluge::plugin::Status'\n"
        b = "../../src/a.h:3:9: error: no member named 'TAIL' in 'deluge::plugin::Status'\n"
        found = fixes(a, E, {"TAIL": "Tail"}, base="build") + fixes(
            b, E, {"TAIL": "Tail"}, base="build/test-arm"
        )
        self.assertEqual(set(found), {Fix("src/a.h", 3, 9, "TAIL", "Tail")})

    def test_a_coloured_diagnostic_parses(self):
        out = (
            "\x1b[1ma.cpp:2:26: \x1b[0m\x1b[0;1;31merror: \x1b[0m\x1b[1mno member named 'TAIL' in "
            "'deluge::plugin::Status'\x1b[0m\n"
        )
        self.assertEqual(
            fixes(out, E, {"TAIL": "Tail"}), [Fix("a.cpp", 2, 26, "TAIL", "Tail")]
        )


class Applying(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name)

    def tearDown(self):
        self.dir.cleanup()

    def plant(self, text: str) -> Path:
        path = self.root / "a.cpp"
        path.write_text(text)
        return path

    def test_apply_replaces_the_token_at_the_column(self):
        path = self.plant("int y;\nx = Status::TAIL;\n")
        self.assertEqual(apply([Fix("a.cpp", 2, 13, "TAIL", "Tail")], self.root), [])
        self.assertEqual(path.read_text(), "int y;\nx = Status::Tail;\n")

    def test_two_fixes_on_one_line_both_land(self):
        path = self.plant("a(S::TAIL, S::TAIL);\n")
        problems = apply(
            [Fix("a.cpp", 1, 6, "TAIL", "Tail"), Fix("a.cpp", 1, 15, "TAIL", "Tail")],
            self.root,
        )
        self.assertEqual(problems, [])
        self.assertEqual(path.read_text(), "a(S::Tail, S::Tail);\n")

    def test_one_place_named_absolute_and_relative_is_fixed_once(self):
        path = self.plant("x = Status::TAIL;\n")
        problems = apply(
            [
                Fix("a.cpp", 1, 13, "TAIL", "Tail"),
                Fix(str(path), 1, 13, "TAIL", "Tail"),
            ],
            self.root,
        )
        self.assertEqual(problems, [])
        self.assertEqual(path.read_text(), "x = Status::Tail;\n")

    def test_a_column_counts_bytes_as_clang_does(self):
        path = self.plant('x = f("\u2014", Status::TAIL);\n')
        self.assertEqual(apply([Fix("a.cpp", 1, 22, "TAIL", "Tail")], self.root), [])
        self.assertEqual(path.read_text(), 'x = f("\u2014", Status::Tail);\n')

    def test_a_column_at_the_qualifier_follows_it_to_the_name(self):
        # clang's typo correction ("did you mean 'hid::button::CV'?") points at the qualifier, not the name
        path = self.plant("x = Instrument::CV;\n")
        self.assertEqual(apply([Fix("a.cpp", 1, 5, "CV", "Cv")], self.root), [])
        self.assertEqual(path.read_text(), "x = Instrument::Cv;\n")

    def test_one_place_reported_at_its_qualifier_and_its_name_is_fixed_once(self):
        path = self.plant("x = Instrument::CV;\n")
        problems = apply(
            [Fix("a.cpp", 1, 17, "CV", "Cv"), Fix("a.cpp", 1, 5, "CV", "Cv")], self.root
        )
        self.assertEqual(problems, [])
        self.assertEqual(path.read_text(), "x = Instrument::Cv;\n")

    def test_a_column_at_a_nested_qualifier_follows_it_to_the_name(self):
        path = self.plant("x = hid::button::CV;\n")
        self.assertEqual(apply([Fix("a.cpp", 1, 5, "CV", "Cv")], self.root), [])
        self.assertEqual(path.read_text(), "x = hid::button::Cv;\n")

    def test_a_template_qualifier_is_refused(self):
        path = self.plant("x = Foo<int>::CV;\n")
        self.assertEqual(len(apply([Fix("a.cpp", 1, 5, "CV", "Cv")], self.root)), 1)
        self.assertEqual(path.read_text(), "x = Foo<int>::CV;\n")

    def test_a_qualifier_followed_by_another_name_is_refused(self):
        path = self.plant("x = Instrument::KIT;\n")
        self.assertEqual(len(apply([Fix("a.cpp", 1, 5, "CV", "Cv")], self.root)), 1)
        self.assertEqual(path.read_text(), "x = Instrument::KIT;\n")

    def test_apply_refuses_a_name_that_only_ends_with_the_old_one(self):
        path = self.plant("x = Status::XTAIL;\n")
        self.assertEqual(
            len(apply([Fix("a.cpp", 1, 14, "TAIL", "Tail")], self.root)), 1
        )
        self.assertEqual(path.read_text(), "x = Status::XTAIL;\n")

    def test_apply_refuses_a_column_that_is_not_the_old_name(self):
        path = self.plant("x = Status::TAIL;\n")
        problems = apply(
            [
                Fix("a.cpp", 1, 13, "TAIL", "Tail"),
                Fix("a.cpp", 1, 1, "TAIL", "Tail"),
            ],
            self.root,
        )
        self.assertEqual(len(problems), 1)
        self.assertIn("a.cpp:1:1", problems[0])
        self.assertEqual(path.read_text(), "x = Status::TAIL;\n")


class CommandLine(unittest.TestCase):
    def test_a_map_without_an_equals_is_a_usage_error(self):
        with (
            contextlib.redirect_stderr(io.StringIO()),
            self.assertRaises(SystemExit) as raised,
        ):
            main(["--enum", E, "--map", "TAIL", "--tree", "build"])
        self.assertEqual(raised.exception.code, 2)

    def test_the_loop_fixes_then_builds_again_until_every_tree_builds(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "src").mkdir()
            source = root / "src" / "a.cpp"
            source.write_text("x = Status::TAIL;\n")
            calls = []

            def build(command, **kwargs):
                calls.append(command)
                broken = "TAIL" in source.read_text()
                out = (
                    "../src/a.cpp:1:13: error: no member named 'TAIL' in 'deluge::plugin::Status'\n"
                    if broken
                    else ""
                )
                return subprocess.CompletedProcess(command, 1 if broken else 0, out, "")

            with (
                mock.patch.object(rename_enumerators, "REPO", root),
                mock.patch.object(rename_enumerators.subprocess, "run", build),
                contextlib.redirect_stdout(io.StringIO()),
            ):
                rc = main(["--enum", E, "--map", "TAIL=Tail", "--tree", "build:Debug"])
            self.assertEqual(rc, 0)
            self.assertEqual(source.read_text(), "x = Status::Tail;\n")
            self.assertEqual(len(calls), 2)
            self.assertEqual(
                calls[0][:5], ["cmake", "--build", "build", "--config", "Debug"]
            )


if __name__ == "__main__":
    unittest.main()
