# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for tidy_scope.py: which files the clang-tidy gates judge, which flags they compile with, and what they read
out of clang-tidy's output.

Gate gates-selftest:
    the shape and move gates' shared runner scopes itself by layers.toml, reads a finding with its check, and treats
    a compiler error as a file it could not judge
"""

from __future__ import annotations

import unittest
from pathlib import Path

import tidy_scope as ts
from test_check_layers import TABLE, Repo


class Scope(unittest.TestCase):
    def setUp(self):
        self.repo = Repo()
        self.config = self.repo.config()

    def tearDown(self):
        self.repo.close()

    def test_a_library_file_is_in_scope(self):
        self.assertTrue(ts.in_scope(self.config, "src/lib/a.h"))

    def test_the_legacy_tree_is_not(self):
        self.assertFalse(ts.in_scope(self.config, "src/deluge/a.cpp"))

    def test_a_src_root_file_is_not(self):
        self.assertFalse(ts.in_scope(self.config, "src/definitions.h"))

    def test_vendor_and_build_segments_are_not(self):
        for path in (
            "src/lib/third_party/x.h",
            "src/lib/target/x.h",
            "src/lib/build/x.h",
        ):
            self.assertFalse(ts.in_scope(self.config, path), path)

    def test_only_c_family_suffixes(self):
        self.assertFalse(ts.in_scope(self.config, "src/lib/notes.md"))
        self.assertFalse(ts.in_scope(self.config, "src/lib/crate.rs"))

    def test_a_directory_the_table_does_not_list_is_not(self):
        self.assertFalse(ts.in_scope(self.config, "src/stray/a.h"))

    def test_a_crates_c_abi_header_is_not(self):
        self.assertFalse(
            ts.in_scope(self.config, "src/lib/crate/include/deluge_lib_crate.h")
        )

    def test_the_platform_directory_is_not(self):
        repo = Repo(TABLE + '\n[[directory]]\npath = "platform"\n')
        try:
            self.assertFalse(
                ts.in_scope(repo.config(), "src/platform/host/compat/arm_neon.h")
            )
        finally:
            repo.close()

    def test_scope_files_lists_the_tree_sorted(self):
        for rel in (
            "src/lib/b.cpp",
            "src/lib/a.h",
            "src/deluge/c.cpp",
            "src/lib/notes.md",
        ):
            self.repo.plant(rel, "\n")
        self.assertEqual(
            ts.scope_files(self.config, self.repo.root),
            ["src/lib/a.h", "src/lib/b.cpp"],
        )


class Parsing(unittest.TestCase):
    def setUp(self):
        self.repo = Path("/r")

    def abs(self, rel: str) -> str:
        return str(self.repo / rel)

    def test_a_finding_in_the_file_is_kept_with_its_check(self):
        out = (
            f"{self.abs('src/lib/a.h')}:3:5: warning: invalid case style for function 'doIt' "
            "[readability-identifier-naming]\n"
        )
        findings, errors = ts.parse_findings(out, self.repo, "src/lib/a.h")
        self.assertEqual(
            findings,
            [
                ts.Finding(
                    "src/lib/a.h",
                    3,
                    "readability-identifier-naming",
                    "invalid case style for function 'doIt'",
                )
            ],
        )
        self.assertEqual(errors, [])

    def test_a_finding_in_another_file_is_dropped(self):
        out = f"{self.abs('src/lib/b.h')}:3:5: warning: invalid case style [readability-identifier-naming]\n"
        findings, errors = ts.parse_findings(out, self.repo, "src/lib/a.h")
        self.assertEqual(findings, [])
        self.assertEqual(errors, [])

    def test_a_compiler_error_anywhere_is_an_error(self):
        out = f"{self.abs('src/lib/b.h')}:1:10: error: 'simde/arm/neon.h' file not found [clang-diagnostic-error]\n"
        findings, errors = ts.parse_findings(out, self.repo, "src/lib/a.h")
        self.assertEqual(findings, [])
        self.assertEqual(len(errors), 1)

    def test_an_error_without_a_check_is_an_error(self):
        out = f"{self.abs('src/lib/a.h')}:7:1: error: expected ';' after class\n"
        findings, errors = ts.parse_findings(out, self.repo, "src/lib/a.h")
        self.assertEqual(findings, [])
        self.assertEqual(len(errors), 1)

    def test_an_error_level_check_finding_is_a_finding(self):
        out = f"{self.abs('src/lib/a.h')}:2:1: error: invalid case style for macro [readability-identifier-naming]\n"
        findings, errors = ts.parse_findings(out, self.repo, "src/lib/a.h")
        self.assertEqual(len(findings), 1)
        self.assertEqual(errors, [])


class Flags(unittest.TestCase):
    def setUp(self):
        self.repo = Repo()
        self.config = self.repo.config()

    def tearDown(self):
        self.repo.close()

    def test_a_library_takes_an_entry_naming_its_root(self):
        db = [
            {
                "directory": "/b/app",
                "file": "/r/src/deluge/m.cpp",
                "arguments": ["cc", "-DAPP", "-c", "/r/src/deluge/m.cpp"],
            },
            {
                "directory": "/b/lib",
                "file": "/r/src/lib/x.cpp",
                "arguments": ["cc", "-DLIB", "-c", "/r/src/lib/x.cpp"],
            },
        ]
        directory, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(directory, "/b/lib")
        self.assertIn("-DLIB", flags)

    def test_a_file_with_no_entry_takes_the_app_entry(self):
        db = [
            {
                "directory": "/b/app",
                "file": "/r/src/deluge/m.cpp",
                "arguments": ["cc", "-DAPP", "-c", "/r/src/deluge/m.cpp"],
            }
        ]
        directory, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(directory, "/b/app")
        self.assertIn("-DAPP", flags)

    def test_a_cpp_file_takes_a_cpp_entry_over_a_c_one(self):
        db = [
            {
                "directory": "/b/c",
                "file": "/r/src/lib/x.c",
                "arguments": ["cc", "-DC", "-c", "/r/src/lib/x.c"],
            },
            {
                "directory": "/b/cpp",
                "file": "/r/src/lib/y.cpp",
                "arguments": ["cc", "-DCPP", "-c", "/r/src/lib/y.cpp"],
            },
        ]
        self.assertEqual(ts.flags_for(db, self.config, "src/lib/a.h")[0], "/b/cpp")
        self.assertEqual(ts.flags_for(db, self.config, "src/lib/z.c")[0], "/b/c")

    def test_a_cpp_file_of_a_library_with_only_c_entries_takes_the_app_entry(self):
        db = [
            {
                "directory": "/b/c",
                "file": "/r/src/lib/x.c",
                "arguments": ["cc", "-DC", "-c", "/r/src/lib/x.c"],
            },
            {
                "directory": "/b/app",
                "file": "/r/src/deluge/m.cpp",
                "arguments": ["cc", "-DAPP", "-c", "/r/src/deluge/m.cpp"],
            },
        ]
        self.assertEqual(ts.flags_for(db, self.config, "src/lib/a.h")[0], "/b/app")

    def test_input_output_and_dependency_flags_are_dropped(self):
        db = [
            {
                "directory": "/b/lib",
                "file": "/r/src/lib/x.cpp",
                "command": "cc -DLIB -MD -MT x.cpp.o -MF x.cpp.o.d -o x.cpp.o -c /r/src/lib/x.cpp",
            }
        ]
        _, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(flags, ["-DLIB", "-MD"])


if __name__ == "__main__":
    unittest.main()
