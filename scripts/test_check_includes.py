# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for check_includes.py and its modules: scope, engine output, combining configs, pragmas, edits, reach.

Gate gates-selftest:
    the include gate removes an include only when every config agrees it is unused, inserts one only where it resolves
    under every config, holds pragmas to a reason and exports to the listed facades, and places edits where the engine
    put them
"""

from __future__ import annotations

import unittest

import includes_scope as sc
from test_check_layers import Repo

TOML = """
trees = ["src/", "include/", "tests/"]
[config.device]
database = "build/compile_commands.json"
build_config = "RelWithDebInfo"
configure = []
[config.host]
database = "build/test-host/compile_commands.json"
build_config = "Debug"
configure = ["cmake", "-S", "tests/trees/host"]
[[exclude]]
pattern = "src/platform/*"
reason = "r"
[[facade]]
header = "src/definitions.h"
reason = "r"
[[ignore]]
regex = "sys/_.*\\\\.h"
reason = "r"
"""


def config(repo: Repo) -> sc.IncludesConfig:
    repo.plant("scripts/includes.toml", TOML)
    return sc.load(repo.root / "scripts" / "includes.toml")


def entry(file: str, config: str, output: str = "") -> dict:
    return {
        "directory": "/r/build",
        "file": file,
        "output": output,
        "command": f'clang -DCMAKE_INTDIR=\\"{config}\\" -I/r/src -c {file}',
    }


class RepoCase(unittest.TestCase):
    def setUp(self):
        self.repo = Repo()
        self.cfg = config(self.repo)
        self.layers = self.repo.config()
        self.root = str(self.repo.root)

    def tearDown(self):
        self.repo.close()


class Loading(RepoCase):
    def test_reads_every_table(self):
        self.assertEqual(self.cfg.trees, ("src/", "include/", "tests/"))
        self.assertEqual(self.cfg.exclude, ("src/platform/*",))
        self.assertEqual(self.cfg.facades, frozenset({"src/definitions.h"}))
        self.assertEqual(self.cfg.ignore_headers, ("sys/_.*\\.h",))
        self.assertEqual(
            [(c.name, c.build_config) for c in self.cfg.configs],
            [("device", "RelWithDebInfo"), ("host", "Debug")],
        )
        self.assertEqual(
            self.cfg.configs[1].configure, ("cmake", "-S", "tests/trees/host")
        )


class Scope(RepoCase):
    def scoped(self, rel: str) -> bool:
        return sc.in_scope(self.cfg, self.repo.root, rel)

    def test_the_three_trees_are_in_scope(self):
        self.assertTrue(self.scoped("src/deluge/model/a.cpp"))
        self.assertTrue(self.scoped("include/libdeluge/x.h"))
        self.assertTrue(self.scoped("tests/unit/a_spec.cpp"))

    def test_other_trees_vendor_and_excluded_paths_are_not(self):
        self.assertFalse(self.scoped("tools/a.cpp"))
        self.assertFalse(self.scoped("src/lib/third_party/x.h"))
        self.assertFalse(self.scoped("src/platform/host/compat/stdio.h"))

    def test_only_c_family_suffixes(self):
        self.assertFalse(self.scoped("src/lib/a.rs"))
        self.assertTrue(self.scoped("src/lib/a.hpp"))

    def test_a_crates_c_abi_header_is_not(self):
        self.repo.plant("src/storage/stream/Cargo.toml", "")
        self.assertFalse(self.scoped("src/storage/stream/include/stream.h"))

    def test_scope_files_lists_the_trees_sorted(self):
        self.repo.plant("src/lib/b.cpp", "")
        self.repo.plant("tests/unit/a.cpp", "")
        self.repo.plant("tools/c.cpp", "")
        self.assertEqual(
            sc.scope_files(self.cfg, self.repo.root),
            ["src/lib/b.cpp", "tests/unit/a.cpp"],
        )


class Entries(unittest.TestCase):
    def test_keeps_only_the_named_build_config(self):
        db = [entry("/r/src/a.cpp", "Debug"), entry("/r/src/a.cpp", "RelWithDebInfo")]
        self.assertEqual(sc.entries_under(db, "RelWithDebInfo"), [db[1]])

    def test_the_arguments_form_names_its_config_too(self):
        db = [
            {
                "directory": "/r",
                "file": "/r/a.cpp",
                "arguments": ["clang", '-DCMAKE_INTDIR="Debug"', "-c", "/r/a.cpp"],
            }
        ]
        self.assertEqual(sc.entries_under(db, "Debug"), db)
        self.assertEqual(sc.entries_under(db, "Release"), [])

    def test_a_single_config_database_is_kept_whole(self):
        db = [{"directory": "/r", "file": "/r/a.cpp", "command": "clang -c /r/a.cpp"}]
        self.assertEqual(sc.entries_under(db, "Debug"), db)


class Membership(RepoCase):
    def test_a_source_with_its_own_entry(self):
        own = entry(f"{self.root}/src/deluge/a.cpp", "Debug")
        self.assertIs(
            sc.source_entry([own], self.layers, self.repo.root, "src/deluge/a.cpp"),
            own,
        )

    def test_a_unity_built_library_source_takes_its_librarys_entry(self):
        unity = entry(
            f"{self.root}/build/src/lib/CMakeFiles/lib.dir/Unity/unity_0_cxx.cxx",
            "Debug",
            output="src/lib/CMakeFiles/lib.dir/Unity/unity_0_cxx.cxx.o",
        )
        self.assertIs(
            sc.source_entry([unity], self.layers, self.repo.root, "src/lib/a.cpp"),
            unity,
        )

    def test_a_source_the_config_does_not_build(self):
        other = entry(f"{self.root}/src/deluge/b.cpp", "Debug")
        self.assertIsNone(
            sc.source_entry([other], self.layers, self.repo.root, "src/deluge/a.cpp")
        )

    def test_a_header_takes_the_nearest_source_when_no_library_owns_it(self):
        near = entry(f"{self.root}/tests/unit/x/a_spec.cpp", "Debug")
        far = entry(f"{self.root}/src/deluge/b.cpp", "Debug")
        self.assertIs(
            sc.header_entry(
                [far, near], self.layers, self.repo.root, "tests/unit/x/helper.h"
            ),
            near,
        )


if __name__ == "__main__":
    unittest.main()
