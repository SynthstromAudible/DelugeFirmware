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

import contextlib
import io
import os
import shutil
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar
from unittest import mock

import check_includes as ci
import includes_edit as ed
import includes_engine as en
import includes_order as od
import includes_reach as rc
import includes_rules as ru
import includes_scope as sc
import tidy_scope as ts
import tidy_shared as ts_shared
import yaml
from test_check_layers import Repo

TOML = """
trees = ["src/", "include/", "tests/"]
include_roots = ["tests", "include"]
c_headers = ["include/libdeluge/*"]
last = ["cppspec.hpp"]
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

[[ignore]]
regex = "c\\\\+\\\\+/.*"
language = "c++"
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
        self.assertEqual(self.cfg.ignore_headers_for("c"), ("sys/_.*\\.h",))
        self.assertEqual(
            self.cfg.ignore_headers_for("c++"), ("sys/_.*\\.h", "c\\+\\+/.*")
        )
        self.assertEqual(self.cfg.c_headers, ("include/libdeluge/*",))
        self.assertEqual(self.cfg.include_roots, ("tests", "include"))
        self.assertEqual(self.cfg.last, ("cppspec.hpp",))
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

    def test_a_source_that_includes_a_source_is_not(self):
        self.repo.plant("tests/unit/a_spec.cpp", "")
        self.repo.plant(
            "tests/unit/fused/a_fused_spec.cpp",
            '#define TWIN 1\n#include "a_spec.cpp" // NOLINT(bugprone-suspicious-include)\n',
        )
        self.assertTrue(self.scoped("tests/unit/a_spec.cpp"))
        self.assertFalse(self.scoped("tests/unit/fused/a_fused_spec.cpp"))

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

    def test_a_unity_built_source_takes_the_unity_entry_that_includes_it(self):
        unity_rel = "build/src/synth/CMakeFiles/synth.dir/Unity/unity_0_cxx.cxx"
        self.repo.plant(
            unity_rel,
            "/* generated by CMake */\n\n"
            f'#include "{self.root}/src/synth/a.cpp"\n\n'
            f'#include "{self.root}/src/synth/b.cpp"\n',
        )
        unity = entry(f"{self.root}/{unity_rel}", "Debug")
        entries = [unity]
        self.assertIs(
            sc.source_entry(entries, self.layers, self.repo.root, "src/synth/b.cpp"),
            unity,
        )
        self.assertIsNone(
            sc.source_entry(entries, self.layers, self.repo.root, "src/synth/c.cpp")
        )

    def test_a_unity_entry_list_is_read_for_what_it_holds_now(self):
        """A list's id outlives what it held (and a freed list's id is reused): the members follow the entries."""
        first = "build/src/synth/CMakeFiles/synth.dir/Unity/unity_0_cxx.cxx"
        second = "build/src/synth/CMakeFiles/synth.dir/Unity/unity_1_cxx.cxx"
        self.repo.plant(first, f'#include "{self.root}/src/synth/a.cpp"\n')
        self.repo.plant(second, f'#include "{self.root}/src/synth/b.cpp"\n')
        entries = [entry(f"{self.root}/{first}", "Debug")]
        self.assertIsNone(
            sc.source_entry(entries, self.layers, self.repo.root, "src/synth/b.cpp")
        )
        entries[:] = [entry(f"{self.root}/{second}", "Debug")]
        self.assertIs(
            sc.source_entry(entries, self.layers, self.repo.root, "src/synth/b.cpp"),
            entries[0],
        )

    def test_a_header_only_c_sources_include_is_c(self):
        includers = {
            "tests/h/s.h": {"tests/h/s.c"},
            "tests/h/m.h": {"tests/h/s.c", "tests/h/t.cpp"},
        }
        self.assertTrue(sc.is_c(self.cfg, "tests/h/s.h", includers))
        self.assertFalse(sc.is_c(self.cfg, "tests/h/m.h", includers))

    def test_another_languages_standard_is_dropped(self):
        self.assertEqual(
            sc.for_language(["-std=gnu++26", "-Ifoo", "-std=gnu17"], "c"),
            ["-Ifoo", "-std=gnu17"],
        )
        self.assertEqual(sc.for_language(["-std=gnu23", "-Ifoo"], "c++"), ["-Ifoo"])

    def test_a_c_judgement_drops_the_cpp_prelude_and_modules(self):
        flags = [
            "-include",
            "/b/std_module/prelude.h",
            "-include/b/std_module/prelude.h",
            "-include",
            "/r/other.h",
            "@x.o.modmap",
            "-fmodule-file=std=a.bmi",
            "-fmodule-output=m.pcm",
            "-Ifoo",
        ]
        self.assertEqual(
            sc.for_language(flags, "c"), ["-include", "/r/other.h", "-Ifoo"]
        )
        self.assertEqual(sc.for_language(flags, "c++"), flags)

    def test_c_files_and_listed_headers_are_c(self):
        self.assertTrue(sc.is_c(self.cfg, "src/base/a.c"))
        self.assertTrue(sc.is_c(self.cfg, "include/libdeluge/app.h"))
        self.assertFalse(sc.is_c(self.cfg, "src/base/a.h"))

    def test_a_c_header_takes_a_c_entry(self):
        cpp = entry(f"{self.root}/include/x.cpp", "Debug")
        c = entry(f"{self.root}/src/base/x.c", "Debug")
        self.assertIs(
            sc.header_entry(
                [cpp, c], self.layers, self.repo.root, "include/libdeluge/app.h", c=True
            ),
            c,
        )

    def test_a_source_the_config_does_not_build(self):
        other = entry(f"{self.root}/src/deluge/b.cpp", "Debug")
        self.assertIsNone(
            sc.source_entry([other], self.layers, self.repo.root, "src/deluge/a.cpp")
        )

    def test_a_header_takes_the_entry_of_a_source_that_includes_it(self):
        spec = entry(f"{self.root}/tests/unit/x/a_spec.cpp", "Debug")
        near = entry(f"{self.root}/tests/support/near.cpp", "Debug")
        includers = {
            "tests/support/printer.h": {"tests/support/umbrella.h"},
            "tests/support/umbrella.h": {"tests/unit/x/a_spec.cpp"},
        }
        self.assertIs(
            sc.header_entry(
                [near, spec],
                self.layers,
                self.repo.root,
                "tests/support/printer.h",
                includers=includers,
            ),
            spec,
        )

    def test_a_header_whose_includers_this_config_does_not_build_is_not_judged(self):
        other = entry(f"{self.root}/src/deluge/b.cpp", "Debug")
        self.assertIsNone(
            sc.header_entry(
                [other],
                self.layers,
                self.repo.root,
                "tests/support/printer.h",
                includers={"tests/support/printer.h": {"tests/unit/x/a_spec.cpp"}},
            )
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


SOURCE = b'#include "board_config.h"\n#include <iterator>\nint main() { return 0; }\n'

FIXES = """---
MainSourceFile: '/r/src/a.cpp'
Diagnostics:
  - DiagnosticName: misc-include-cleaner
    DiagnosticMessage:
      Message: included header board_config.h is not used directly
      FilePath: '/r/src/a.cpp'
      FileOffset: 0
      Replacements:
        - FilePath: '/r/src/a.cpp'
          Offset: 0
          Length: 26
          ReplacementText: ''
    Level: Warning
  - DiagnosticName: misc-include-cleaner
    DiagnosticMessage:
      Message: no header providing "std::size_t" is directly included
      FilePath: '/r/src/a.cpp'
      FileOffset: 60
      Replacements:
        - FilePath: '/r/src/a.cpp'
          Offset: 26
          Length: 0
          ReplacementText: "#include <cstddef>\\n"
    Level: Warning
  - DiagnosticName: misc-include-cleaner
    DiagnosticMessage:
      Message: no header providing "std::ptrdiff_t" is directly included
      FilePath: '/r/src/a.cpp'
      FileOffset: 61
      Replacements: []
    Level: Warning
...
"""


class Parsing(unittest.TestCase):
    def test_reads_removals_and_insertions(self):
        j = en.parse(FIXES, "", Path("/r"), "src/a.cpp", SOURCE)
        self.assertEqual(j.removals, (en.Removal('#include "board_config.h"', 0, 26),))
        self.assertEqual(j.insertions, (en.Insertion("<cstddef>", 26),))
        self.assertEqual(j.errors, ())

    def test_a_compiler_error_is_kept(self):
        out = (
            "/r/src/a.cpp:1:10: error: 'x.h' file not found [clang-diagnostic-error]\n"
        )
        j = en.parse("", out, Path("/r"), "src/a.cpp", SOURCE)
        self.assertEqual(len(j.errors), 1)

    def test_another_files_replacements_are_dropped(self):
        other = FIXES.replace(
            "FilePath: '/r/src/a.cpp'\n          Offset: 0",
            "FilePath: '/r/src/b.h'\n          Offset: 0",
        )
        j = en.parse(other, "", Path("/r"), "src/a.cpp", SOURCE)
        self.assertEqual(j.removals, ())


class Command(unittest.TestCase):
    def test_runs_only_the_include_check_with_the_ignore_list(self):
        cmd = ts.shared_command(
            "tidy",
            Path("/r"),
            "src/a.h",
            ["-I/r/src"],
            "c++",
            ("sys/_.*",),
            Path("/t/f.yaml"),
            full=False,
        )
        self.assertIn("--checks=-*,misc-include-cleaner", cmd)
        self.assertIn("--export-fixes=/t/f.yaml", cmd)
        self.assertTrue(
            any(
                "misc-include-cleaner.IgnoreHeaders" in a and "sys/_.*" in a
                for a in cmd
            )
        )
        self.assertEqual(cmd[-3:], ["-x", "c++-header", "-I/r/src"])

    def test_a_c_header_is_read_as_a_c_header(self):
        cmd = ts.shared_command(
            "tidy",
            Path("/r"),
            "include/a.h",
            [],
            "c",
            (),
            Path("/t/f.yaml"),
            full=False,
        )
        self.assertEqual(cmd[-2:], ["-x", "c-header"])


@unittest.skipUnless(
    shutil.which("clang-tidy") and shutil.which("clang++"),
    "needs clang-tidy and clang++",
)
class RealEngine(unittest.TestCase):
    def test_an_unused_include_and_a_missing_one(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "src").mkdir()
            source = root / "src" / "a.cpp"
            source.write_text(
                "#include <vector>\nstd::size_t f() { return sizeof(int); }\n"
            )
            e = {
                "directory": d,
                "file": str(source),
                "arguments": ["clang++", "-std=c++23", "-c", str(source)],
            }
            j = en.judge(root, "src/a.cpp", e, (), "c++")
            self.assertEqual([r.line for r in j.removals], ["#include <vector>"])
            self.assertEqual([i.header for i in j.insertions], ["<cstddef>"])

    def test_the_ignore_list_stops_a_removal(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "src").mkdir()
            source = root / "src" / "a.cpp"
            source.write_text("#include <vector>\nint f() { return 0; }\n")
            e = {
                "directory": d,
                "file": str(source),
                "arguments": ["clang++", "-std=c++23", "-c", str(source)],
            }
            self.assertEqual(
                en.judge(root, "src/a.cpp", e, ("vector",), "c++").removals, ()
            )

    def test_syntax_errors_compiles_a_text_as_the_file(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "src").mkdir()
            (root / "src" / "b.h").write_text("struct B { int x; };\n")
            e = {
                "directory": d,
                "file": str(root / "src" / "a.cpp"),
                "arguments": [
                    "clang++",
                    "-std=c++23",
                    "-MD",
                    "-c",
                    str(root / "src" / "a.cpp"),
                ],
            }
            good = b'#include "b.h"\nstatic int f(B b) { return b.x; }\n'
            bad = b"struct B;\nstatic int f(B& b) { return b.x; }\n"
            self.assertEqual(en.syntax_errors(root, "src/a.cpp", e, "c++", good), ())
            errors = en.syntax_errors(root, "src/a.cpp", e, "c++", bad)
            self.assertEqual(len(errors), 1)
            self.assertIn("incomplete type", errors[0])
            self.assertEqual(sorted(p.name for p in root.rglob("*.d")), [])

    def test_syntax_errors_reports_every_error(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "src").mkdir()
            e = {
                "directory": d,
                "file": str(root / "src" / "a.cpp"),
                "arguments": [
                    "clang++",
                    "-std=c++23",
                    "-c",
                    str(root / "src" / "a.cpp"),
                ],
            }
            text = "".join(f"static int f{n}() {{ return u{n}; }}\n" for n in range(30))
            errors = en.syntax_errors(root, "src/a.cpp", e, "c++", text.encode())
            self.assertGreater(len(errors), 20)

    def test_syntax_errors_needs_the_declaration_a_definition_implements(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "src").mkdir()
            (root / "src" / "api.h").write_text('extern "C" int api_entry(void);\n')
            e = {
                "directory": d,
                "file": str(root / "src" / "a.cpp"),
                "arguments": [
                    "clang++",
                    "-std=c++23",
                    "-c",
                    str(root / "src" / "a.cpp"),
                ],
            }
            declared = b'#include "api.h"\nint api_entry(void) { return 0; }\n'
            undeclared = b"int api_entry(void) { return 0; }\n"
            self.assertEqual(
                en.syntax_errors(root, "src/a.cpp", e, "c++", declared), ()
            )
            self.assertEqual(
                len(en.syntax_errors(root, "src/a.cpp", e, "c++", undeclared)), 1
            )

    def test_resolves_a_standard_header_and_refuses_a_missing_one(self):
        e = {
            "directory": "/",
            "file": "/x.cpp",
            "arguments": ["clang++", "-std=c++23", "-c", "/x.cpp"],
        }
        self.assertTrue(en.resolves(e, Path("/tmp/x.cpp"), "<vector>", "c++"))
        self.assertFalse(
            en.resolves(e, Path("/tmp/x.cpp"), '"no/such/header.h"', "c++")
        )

    def test_resolves_in_c_with_a_c_entrys_flags(self):
        e = {
            "directory": "/",
            "file": "/x.c",
            "arguments": ["clang", "-std=gnu17", "-c", "/x.c"],
        }
        self.assertTrue(en.resolves(e, Path("/tmp/x.c"), "<stdint.h>", "c"))


LOG = en.Removal('#include "log.h"', 0, 17)
ITER = en.Removal("#include <iterator>", 17, 20)


def judgement(removals=(), insertions=()):
    return en.Judgement(tuple(removals), tuple(insertions), ())


def always(config: str, header: str) -> bool:
    return True


class Combining(unittest.TestCase):
    def test_removes_only_what_every_config_finds_unused(self):
        out = ru.combine(
            {"device": judgement([LOG, ITER]), "host": judgement([ITER])}, always
        )
        self.assertEqual(out.remove, (ITER,))

    def test_a_single_judging_config_decides_alone(self):
        out = ru.combine({"device": judgement([LOG])}, always)
        self.assertEqual(out.remove, (LOG,))

    def test_inserts_what_any_config_misses(self):
        cstddef = en.Insertion("<cstddef>", 5)
        out = ru.combine(
            {"device": judgement(insertions=[cstddef]), "host": judgement()}, always
        )
        self.assertEqual(out.insert, (cstddef,))
        self.assertEqual(out.wanted_by, {"<cstddef>": ("device",)})

    def test_a_header_one_config_cannot_find_is_left_to_a_human(self):
        neon = en.Insertion("<arm_neon.h>", 5)
        out = ru.combine(
            {"device": judgement(insertions=[neon]), "host": judgement()},
            lambda config, header: config == "device",
        )
        self.assertEqual(out.insert, ())
        self.assertEqual(len(out.hand), 1)
        self.assertIn("<arm_neon.h>", out.hand[0])
        self.assertIn("host", out.hand[0])

    def test_a_config_that_could_not_judge_withholds_removals(self):
        out = ru.combine({"device": judgement([LOG])}, always, unjudged=("host",))
        self.assertEqual(out.remove, ())

    def test_an_insertion_must_resolve_where_the_file_could_not_be_judged(self):
        neon = en.Insertion("<arm_neon.h>", 5)
        out = ru.combine(
            {"device": judgement(insertions=[neon])},
            lambda config, header: config == "device",
            unjudged=("host",),
        )
        self.assertEqual(out.insert, ())
        self.assertIn("host", out.hand[0])

    def test_no_judging_config_means_no_edits(self):
        out = ru.combine({}, always)
        self.assertEqual((out.remove, out.insert, out.hand), ((), (), ()))


class Pragmas(unittest.TestCase):
    FACADES = frozenset({"src/definitions.h"})

    def findings(self, rel, line):
        return ru.pragma_findings(rel, [line], self.FACADES)

    def test_a_keep_with_a_reason_passes(self):
        self.assertEqual(
            self.findings(
                "src/a.cpp", "#include <x> // IWYU pragma: keep — overrides printf"
            ),
            [],
        )

    def test_a_keep_without_a_reason_fails(self):
        self.assertEqual(
            len(self.findings("src/a.cpp", "#include <x> // IWYU pragma: keep")), 1
        )
        self.assertEqual(
            len(self.findings("src/a.cpp", "#include <x> // IWYU pragma: keep -")), 1
        )

    def test_an_export_in_a_listed_facade_passes(self):
        self.assertEqual(
            self.findings(
                "src/definitions.h", '#include "b.h" // IWYU pragma: export — b is here'
            ),
            [],
        )

    def test_an_export_elsewhere_fails(self):
        out = self.findings("src/a.h", '#include "b.h" // IWYU pragma: export — reason')
        self.assertEqual(len(out), 1)
        self.assertIn("facade", out[0])

    def test_other_pragmas_fail(self):
        self.assertEqual(
            len(self.findings("src/a.h", '// IWYU pragma: private, include "b.h"')), 1
        )


TEXT = b'#include "a.h"\n#include "b.h"\n\n#include <vector>\n\nint x;\n'


class Editing(unittest.TestCase):
    def test_removes_whole_lines(self):
        out = ed.apply(TEXT, (en.Removal('#include "b.h"', 15, 15),), ())
        self.assertEqual(out, b'#include "a.h"\n\n#include <vector>\n\nint x;\n')

    def test_inserts_at_the_engines_offset(self):
        out = ed.apply(TEXT, (), (en.Insertion("<cstddef>", 31),))
        self.assertEqual(
            out,
            b'#include "a.h"\n#include "b.h"\n\n#include <cstddef>\n#include <vector>\n\nint x;\n',
        )

    def test_a_removal_and_an_insertion_at_one_offset_keep_the_insertion(self):
        out = ed.apply(
            TEXT, (en.Removal('#include "b.h"', 15, 15),), (en.Insertion('"c.h"', 15),)
        )
        self.assertEqual(
            out, b'#include "a.h"\n#include "c.h"\n\n#include <vector>\n\nint x;\n'
        )

    def test_insertions_at_one_offset_land_sorted(self):
        out = ed.apply(
            TEXT, (), (en.Insertion("<optional>", 31), en.Insertion("<cstddef>", 31))
        )
        self.assertIn(
            b"#include <cstddef>\n#include <optional>\n#include <vector>\n", out
        )

    def test_a_removal_whose_text_moved_is_refused(self):
        with self.assertRaises(ValueError):
            ed.apply(TEXT, (en.Removal('#include "zzz.h"', 15, 15),), ())


class Settling(unittest.TestCase):
    """Removals the file does not compile without go back, each kept with the error it caused."""

    ORIGINAL = b'#include "a.h"\n#include "b.h"\n#include "c.h"\n\nint x;\n'
    A = en.Removal('#include "a.h"', 0, 15)
    B = en.Removal('#include "b.h"', 15, 15)
    C = en.Removal('#include "c.h"', 30, 15)

    @staticmethod
    def needs_b(text: bytes) -> dict[str, tuple[str, ...]]:
        """device fails without b.h; host compiles either way."""
        ok = b'"b.h"' in text
        return {
            "device": ()
            if ok
            else (
                "x.cpp:5:1: error: incomplete type 'B' named in nested name specifier",
            ),
            "host": (),
        }

    def test_a_file_that_still_compiles_keeps_every_removal(self):
        out, kept = ed.settle(self.ORIGINAL, (self.A, self.C), (), self.needs_b)
        self.assertEqual(out, b'#include "b.h"\n\nint x;\n')
        self.assertEqual(kept, [])

    def test_a_removal_it_does_not_compile_without_is_kept_with_its_error(self):
        out, kept = ed.settle(self.ORIGINAL, (self.A, self.B, self.C), (), self.needs_b)
        self.assertEqual(
            out,
            b"#include \"b.h\" // IWYU pragma: keep \xe2\x80\x94 device: incomplete type 'B' named in nested name "
            b"specifier\n\nint x;\n",
        )
        self.assertEqual([r.line for r, _ in kept], ['#include "b.h"'])

    def test_an_error_the_original_had_does_not_count_but_a_new_one_does(self):
        def errors(text: bytes) -> dict[str, tuple[str, ...]]:
            old = ("x.cpp:9:1: error: no previous prototype for function 'g'",)
            return {
                "device": old
                if b'"b.h"' in text
                else (*old, "x.cpp:5:1: error: unknown type name 'B'")
            }

        _, kept = ed.settle(self.ORIGINAL, (self.A, self.B, self.C), (), errors)
        self.assertEqual([r.line for r, _ in kept], ['#include "b.h"'])

    def test_a_config_that_failed_before_does_not_count(self):
        def always_broken(text: bytes) -> dict[str, tuple[str, ...]]:
            return {"device": ("x.cpp:1:1: error: something else",)}

        out, kept = ed.settle(
            self.ORIGINAL, (self.A, self.B, self.C), (), always_broken
        )
        self.assertEqual(out, b"\nint x;\n")
        self.assertEqual(kept, [])


class Reaching(RepoCase):
    def reach(self, changed, facades=frozenset()):
        scope = sorted(
            p.relative_to(self.repo.root).as_posix()
            for p in (self.repo.root / "src").rglob("*")
            if p.is_file() and p.suffix in (".h", ".cpp")
        )
        return rc.reach(
            self.repo.root, self.layers, scope, changed, facades, ("tests",)
        )

    def test_the_direct_includers_of_a_changed_header(self):
        self.repo.plant("src/deluge/a.h", "")
        self.repo.plant("src/deluge/b.cpp", '#include "a.h"\n')
        self.repo.plant("src/deluge/c.cpp", "")
        self.assertEqual(
            self.reach(["src/deluge/a.h"]), ["src/deluge/a.h", "src/deluge/b.cpp"]
        )

    def test_an_angle_include_under_an_include_root_counts(self):
        self.repo.plant("src/lib/a.h", "")
        self.repo.plant("src/deluge/b.cpp", "#include <lib/a.h>\n#include <vector>\n")
        self.assertEqual(
            self.reach(["src/lib/a.h"]), ["src/deluge/b.cpp", "src/lib/a.h"]
        )

    def test_an_include_under_an_extra_root_counts(self):
        self.repo.plant("tests/support/spec_main.h", "")
        self.repo.plant("src/lib/a_spec.cpp", '#include "support/spec_main.h"\n')
        graph = rc.includers(
            self.repo.root, self.layers, ["src/lib/a_spec.cpp"], ("tests",)
        )
        self.assertEqual(graph, {"tests/support/spec_main.h": {"src/lib/a_spec.cpp"}})

    def test_an_include_resolves_by_a_unique_suffix_among_the_scope(self):
        self.repo.plant("tests/integration/scenarios/g.h", "")
        self.repo.plant("tests/integration/d/x.cpp", '#include "scenarios/g.h"\n')
        scope = ["tests/integration/d/x.cpp", "tests/integration/scenarios/g.h"]
        graph = rc.includers(self.repo.root, self.layers, scope)
        self.assertEqual(
            graph, {"tests/integration/scenarios/g.h": {"tests/integration/d/x.cpp"}}
        )

    def test_an_angled_include_is_not_looked_for_beside_the_includer(self):
        self.repo.plant("src/deluge/util/string.h", "")
        self.repo.plant("src/deluge/util/pack.c", "#include <string.h>\n")
        scope = ["src/deluge/util/pack.c", "src/deluge/util/string.h"]
        self.assertEqual(rc.includers(self.repo.root, self.layers, scope), {})

    def test_an_angled_include_resolves_under_an_include_root(self):
        self.repo.plant("src/deluge/util/string.h", "")
        self.repo.plant("src/deluge/a.cpp", "#include <util/string.h>\n")
        scope = ["src/deluge/a.cpp", "src/deluge/util/string.h"]
        self.assertEqual(
            rc.includers(self.repo.root, self.layers, scope),
            {"src/deluge/util/string.h": {"src/deluge/a.cpp"}},
        )

    def test_a_change_to_the_gate_or_the_build_reaches_everything(self):
        for path in (
            "scripts/includes.toml",
            "scripts/includes_engine.py",
            ".clangd",
            "cmake/deps.cmake",
            "src/deluge/CMakeLists.txt",
        ):
            self.assertTrue(rc.changes_everything(["src/a.cpp", path]), path)
        self.assertFalse(rc.changes_everything(["src/a.cpp", "docs/dev/includes.md"]))

    def test_an_ambiguous_suffix_resolves_to_nothing(self):
        self.repo.plant("tests/a/g.h", "")
        self.repo.plant("tests/b/g.h", "")
        self.repo.plant("tests/c/x.cpp", '#include "g.h"\n')
        scope = ["tests/a/g.h", "tests/b/g.h", "tests/c/x.cpp"]
        self.assertEqual(rc.includers(self.repo.root, self.layers, scope), {})

    def test_not_through_an_ordinary_header(self):
        self.repo.plant("src/deluge/a.h", "")
        self.repo.plant("src/deluge/m.h", '#include "a.h"\n')
        self.repo.plant("src/deluge/u.cpp", '#include "m.h"\n')
        self.assertEqual(
            self.reach(["src/deluge/a.h"]), ["src/deluge/a.h", "src/deluge/m.h"]
        )

    def test_through_a_facade(self):
        self.repo.plant("src/deluge/a.h", "")
        self.repo.plant("src/deluge/m.h", '#include "a.h" // IWYU pragma: export — r\n')
        self.repo.plant("src/deluge/u.cpp", '#include "m.h"\n')
        self.assertEqual(
            self.reach(["src/deluge/a.h"], frozenset({"src/deluge/m.h"})),
            ["src/deluge/a.h", "src/deluge/m.h", "src/deluge/u.cpp"],
        )

    def test_a_changed_file_out_of_scope_is_dropped(self):
        self.repo.plant("src/deluge/a.h", "")
        self.assertEqual(
            self.reach(["tools/x.py", "src/deluge/a.h"]), ["src/deluge/a.h"]
        )


BROKEN = en.Judgement((), (), ("error: x",))


class Databases(unittest.TestCase):
    """A judging tree regenerates what a changed CMake file left stale, a dependency pin's say, and is configured
    afresh when its command or the environment it was configured in changes."""

    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.tree = Path(scratch.name)
        self.regenerated = mock.Mock(return_value=[])
        for target, name, value in (
            (ci, "REPO", self.tree),
            (ci, "current_database", self.regenerated),
        ):
            patch = mock.patch.object(target, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def ensure(self, script: str = "") -> int:
        """Ensures the database; returns how many times the tree has been configured."""
        build = sc.BuildConfig(
            "host",
            "db.json",
            "Debug",
            ("sh", "-c", f"echo x >> configured; echo '[]' > db.json; {script}"),
        )
        self.assertEqual(ci.ensure_database(build), self.tree / "db.json")
        return len((self.tree / "configured").read_text().splitlines())

    def test_a_configured_tree_only_regenerates_what_is_stale(self):
        self.assertEqual(self.ensure(), 1)
        self.regenerated.assert_not_called()
        self.assertEqual(self.ensure(), 1)
        self.regenerated.assert_called_once()

    def test_another_command_or_environment_configures_again(self):
        self.ensure()
        self.assertEqual(self.ensure("true"), 2)
        with mock.patch.dict(os.environ, {"DELUGE_LLVM_ROOT": "/another/llvm"}):
            self.assertEqual(self.ensure("true"), 3)

    def test_a_tree_that_does_not_regenerate_is_configured_again(self):
        self.ensure()
        self.regenerated.return_value = "regenerating failed"
        self.assertEqual(self.ensure(), 2)

    def test_a_tree_configured_before_the_stamp_is_configured_again(self):
        (self.tree / "db.json").write_text("[]")
        self.assertEqual(self.ensure(), 1)

    def test_regenerating_does_not_see_gits_hook_variables(self):
        self.ensure()
        with mock.patch.dict(os.environ, {"GIT_INDEX_FILE": "/elsewhere/index"}):
            self.ensure()
        run = self.regenerated.call_args.args[1]
        self.assertNotIn("GIT_INDEX_FILE", run.keywords["env"])

    def test_a_failed_configure_shows_its_output_and_gives_no_database(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "db.json").write_text("[]")
            build = sc.BuildConfig(
                "host", "db.json", "Debug", ("sh", "-c", "echo broken; exit 1")
            )
            err = io.StringIO()
            with mock.patch.object(ci, "REPO", root), contextlib.redirect_stderr(err):
                self.assertIsNone(ci.ensure_database(build))
            self.assertIn("broken", err.getvalue())

    def test_a_configure_does_not_see_gits_hook_variables(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            build = sc.BuildConfig(
                "host",
                "db.json",
                "Debug",
                ("sh", "-c", 'test -z "$GIT_INDEX_FILE" && echo "[]" > db.json'),
            )
            with (
                mock.patch.object(ci, "REPO", root),
                mock.patch.dict(os.environ, {"GIT_INDEX_FILE": "/elsewhere/index"}),
            ):
                self.assertEqual(ci.ensure_database(build), root / "db.json")

    def test_a_tree_without_a_configure_step_needs_its_database(self):
        with tempfile.TemporaryDirectory() as d:
            build = sc.BuildConfig("device", "db.json", "RelWithDebInfo", ())
            with mock.patch.object(ci, "REPO", Path(d)):
                self.assertIsNone(ci.ensure_database(build))


class Arguments(unittest.TestCase):
    def refused(self, *argv: str) -> str:
        err = io.StringIO()
        with contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as raised:
            ci.main(list(argv))
        self.assertEqual(raised.exception.code, 2)
        return err.getvalue()

    def test_no_remove_needs_fix(self):
        self.assertIn("only with --fix", self.refused("--no-remove"))

    def test_reach_takes_no_files(self):
        self.assertIn("give it no files", self.refused("--reach", "next", "src/a.cpp"))


class SortingOutcomes(unittest.TestCase):
    CSTDDEF = en.Insertion("<cstddef>", 5)

    def outcome(self, remove=(), insert=()):
        return ru.Outcome(
            tuple(remove),
            tuple(insert),
            {i.header: ("device",) for i in insert},
            (),
        )

    def test_a_check_reports_every_edit(self):
        findings, to_fix = ci.sort_outcomes(
            [("a.cpp", self.outcome([LOG], [self.CSTDDEF]), [])],
            fix=False,
            no_remove=False,
        )
        self.assertEqual(
            findings, ['a.cpp: -#include "log.h"', "a.cpp: +<cstddef> (device)"]
        )
        self.assertEqual(to_fix, [])

    def test_fix_owes_nothing_it_makes(self):
        findings, to_fix = ci.sort_outcomes(
            [("a.cpp", self.outcome([LOG], [self.CSTDDEF]), [])],
            fix=True,
            no_remove=False,
        )
        self.assertEqual(findings, [])
        self.assertEqual(to_fix[0][2], (LOG,))

    def test_no_remove_still_reports_the_removals_it_holds_back(self):
        results = [
            ("a.cpp", self.outcome([LOG], [self.CSTDDEF]), []),
            ("b.cpp", self.outcome([ITER]), []),
        ]
        findings, to_fix = ci.sort_outcomes(results, fix=True, no_remove=True)
        self.assertEqual(
            findings, ['a.cpp: -#include "log.h"', "b.cpp: -#include <iterator>"]
        )
        self.assertEqual([(rel, remove) for rel, _, remove in to_fix], [("a.cpp", ())])


class Driving(RepoCase):
    def entries(self, *, device=(), host=()):
        return {
            "device": [entry(f"{self.root}/{f}", "RelWithDebInfo") for f in device],
            "host": [entry(f"{self.root}/{f}", "Debug") for f in host],
        }

    def judge_file(self, rel, entries, verdicts):
        def judge(repo, rel_path, e, ignore, language, **kwargs):
            return verdicts["device" if "RelWithDebInfo" in e["command"] else "host"]

        return ci.judge_file(
            self.repo.root,
            self.layers,
            self.cfg,
            entries,
            rel,
            judge=judge,
            resolves=lambda e, including, header, language: True,
        )

    def test_a_source_is_judged_only_by_the_configs_that_build_it(self):
        self.repo.plant("src/deluge/a.cpp", "")
        out, findings = self.judge_file(
            "src/deluge/a.cpp",
            self.entries(device=["src/deluge/a.cpp"], host=["src/deluge/other.cpp"]),
            {"device": judgement([LOG]), "host": judgement()},
        )
        self.assertEqual(out.remove, (LOG,))
        self.assertEqual(findings, [])

    def test_a_source_no_config_builds_is_a_finding(self):
        self.repo.plant("src/deluge/a.cpp", "")
        _, findings = self.judge_file(
            "src/deluge/a.cpp", self.entries(device=["src/deluge/b.cpp"]), {}
        )
        self.assertEqual(len(findings), 1)
        self.assertIn("no build config", findings[0])

    def test_a_header_one_config_cannot_compile_loses_nothing(self):
        self.repo.plant("src/deluge/a.h", "")
        out, findings = self.judge_file(
            "src/deluge/a.h",
            self.entries(device=["src/deluge/b.cpp"], host=["src/deluge/b.cpp"]),
            {"device": judgement([LOG]), "host": BROKEN},
        )
        self.assertEqual(out.remove, ())
        self.assertEqual(findings, [])

    def test_a_header_compiling_nowhere_is_a_finding(self):
        self.repo.plant("src/deluge/a.h", "")
        _, findings = self.judge_file(
            "src/deluge/a.h",
            self.entries(device=["src/deluge/b.cpp"], host=["src/deluge/b.cpp"]),
            {"device": BROKEN, "host": BROKEN},
        )
        self.assertIn("compiles standalone under no build config", findings[0])

    def test_a_header_no_built_source_includes_is_a_finding(self):
        self.repo.plant("tests/support/p.h", "")
        _, findings = ci.judge_file(
            self.repo.root,
            self.layers,
            self.cfg,
            self.entries(host=["src/deluge/b.cpp"]),
            "tests/support/p.h",
            judge=lambda *a: judgement(),
            resolves=lambda *a: True,
            includers={"tests/support/p.h": {"tests/unit/x_spec.cpp"}},
        )
        self.assertIn("no build config builds a file that includes it", findings[0])

    def test_a_source_with_compiler_errors_is_a_finding(self):
        self.repo.plant("src/deluge/a.cpp", "")
        _, findings = self.judge_file(
            "src/deluge/a.cpp",
            self.entries(device=["src/deluge/a.cpp"]),
            {"device": BROKEN},
        )
        self.assertIn("error: x", findings[0])


REPO_ROOT = Path(__file__).resolve().parent.parent


class FixingAFile(RepoCase):
    def test_a_removal_a_config_needs_is_kept_and_the_rest_go(self):
        self.repo.plant("src/lib/a.cpp", '#include "b.h"\n#include "c.h"\nint x;\n')

        def errors(repo, rel, e, language, text):
            return (
                () if b'"b.h"' in text else ("a.cpp:3:1: error: unknown type name 'B'",)
            )

        kept = ci.fix_file(
            self.repo.root,
            "src/lib/a.cpp",
            (en.Removal('#include "b.h"', 0, 15), en.Removal('#include "c.h"', 15, 15)),
            (),
            "c++",
            [("device", {})],
            errors=errors,
        )
        self.assertEqual(len(kept), 1)
        self.assertEqual(
            (self.repo.root / "src/lib/a.cpp").read_text(),
            "#include \"b.h\" // IWYU pragma: keep — device: unknown type name 'B'\nint x;\n",
        )


class Ordering(unittest.TestCase):
    """The headers that bring CppSpec's macros come after every other include: first the ones that also bring headers
    of ours (bodies), then the ones that bring only CppSpec."""

    # spec_main.h brings only CppSpec; body.h brings CppSpec and a header of ours.
    GRAPH: ClassVar[dict[str, set[str]]] = {
        "tests/support/spec_main.h": {"tests/unit/a_spec.cpp"},
        "tests/support/body.h": {"tests/unit/a_spec.cpp"},
        "src/dsp/fixed/delay/delay_kernel.h": {
            "tests/support/body.h",
            "tests/unit/a_spec.cpp",
        },
        "tests/support/plain.h": {"tests/unit/a_spec.cpp"},
    }
    TEXTS: ClassVar[dict[str, str]] = {
        "tests/support/spec_main.h": '#include "cppspec.hpp"\n',
        "tests/support/body.h": '#include "dsp/fixed/delay/delay_kernel.h"\n\n#include "cppspec.hpp"\n',
        "tests/support/plain.h": "",
        "src/dsp/fixed/delay/delay_kernel.h": "",
    }
    LAST = ("cppspec.hpp",)

    def order(self):
        return od.Last.of(self.LAST, self.TEXTS, self.GRAPH)

    def test_headers_that_reach_cppspec_are_last_and_bodies_are_told_apart(self):
        last = self.order()
        self.assertEqual(
            last.headers, {"tests/support/spec_main.h", "tests/support/body.h"}
        )
        self.assertEqual(last.bodies, {"tests/support/body.h"})

    def test_an_include_after_the_last_ones_is_a_finding(self):
        text = '#include "support/spec_main.h"\n#include "dsp/fixed/delay/delay_kernel.h"\n#include <vector>\n'
        found = self.order().findings("tests/unit/a_spec.cpp", text)
        self.assertEqual(len(found), 1)
        self.assertIn('"dsp/fixed/delay/delay_kernel.h"', found[0])
        self.assertIn('"support/spec_main.h"', found[0])

    def test_a_body_after_cppspec_is_a_finding(self):
        text = (
            '#include <vector>\n\n#include "cppspec.hpp"\n#include "support/body.h"\n'
        )
        found = self.order().findings("tests/unit/a_spec.cpp", text)
        self.assertEqual(len(found), 1)
        self.assertIn('"support/body.h"', found[0])

    def test_the_tiers_in_order_are_clean(self):
        text = (
            '#include "dsp/fixed/delay/delay_kernel.h"\n#include <vector>\n\n#include "support/body.h"\n\n'
            '#include "cppspec.hpp"\n#include "support/spec_main.h"\n'
        )
        self.assertEqual(self.order().findings("tests/unit/a_spec.cpp", text), [])

    def test_placing_moves_bodies_then_cppspec_into_final_blocks(self):
        text = (
            "// header\n"
            '#include "support/spec_main.h"\n'
            '#include "dsp/fixed/delay/delay_kernel.h"\n'
            "#include <cppspec.hpp>\n"
            '#include "support/body.h"\n'
            "#include <vector>\n"
            "\n"
            "int x;\n"
        )
        self.assertEqual(
            self.order().place("tests/unit/a_spec.cpp", text),
            "// header\n"
            '#include "dsp/fixed/delay/delay_kernel.h"\n'
            "#include <vector>\n"
            "\n"
            '#include "support/body.h"\n'
            "\n"
            '#include "support/spec_main.h"\n'
            "#include <cppspec.hpp>\n"
            "\n"
            "int x;\n",
        )

    def test_placing_a_clean_file_changes_nothing(self):
        text = '#include <vector>\n\n#include "cppspec.hpp"\n'
        self.assertEqual(self.order().place("tests/unit/a_spec.cpp", text), text)

    def test_includes_under_a_conditional_stay_put(self):
        text = '#include "support/spec_main.h"\n#if X\n#include "a.h"\n#endif\n'
        self.assertEqual(self.order().findings("tests/unit/a_spec.cpp", text), [])


class SharedInputs(RepoCase):
    """The clang-tidy and shape gates compile a file as the include gate's device config does, so the three share one
    clang-tidy pass (tidy_scope.shared_pass())."""

    def batch(self, n: int, members: list[str]) -> dict:
        rel = f"build/src/synth/CMakeFiles/synth.dir/Unity/unity_{n}_cxx.cxx"
        self.repo.plant(rel, "".join(f'#include "{self.root}/{m}"\n' for m in members))
        return entry(f"{self.root}/{rel}", "RelWithDebInfo")

    def test_a_unity_built_source_takes_its_own_batch_as_the_include_gate_does(self):
        self.repo.plant("src/synth/a.cpp", "int a;\n")
        self.repo.plant("src/synth/b.cpp", "int b;\n")
        database = [
            self.batch(0, ["src/synth/a.cpp"]),
            self.batch(1, ["src/synth/b.cpp"]),
        ]
        inputs = ts_shared.shared_inputs(
            self.repo.root,
            self.layers,
            database,
            "src/synth/b.cpp",
            cfg=self.cfg,
            graph={},
        )
        self.assertIs(inputs.entry, database[1])
        self.assertEqual(inputs.language, "c++")
        self.assertEqual(inputs.ignore_headers, self.cfg.ignore_headers_for("c++"))
        self.assertEqual(
            inputs.flags, sc.for_language(ts.compile_args(database[1]), "c++")
        )

    def test_a_file_the_device_config_does_not_build_borrows_as_before(self):
        self.repo.plant("src/synth/c.cpp", "int c;\n")
        database = [self.batch(0, ["src/synth/a.cpp"])]
        inputs = ts_shared.shared_inputs(
            self.repo.root,
            self.layers,
            database,
            "src/synth/c.cpp",
            cfg=self.cfg,
            graph={},
        )
        self.assertEqual(
            (inputs.directory, inputs.flags),
            ts.flags_for(database, self.layers, "src/synth/c.cpp"),
        )

    def build(self, files: list[str]) -> mock.Mock:
        database = [self.batch(0, ["src/synth/a.cpp"])]
        with (
            mock.patch.object(ts_shared, "_config", return_value=self.cfg),
            mock.patch.object(ts_shared, "_graph", return_value={}),
            mock.patch.object(ts_shared, "build_modules", return_value=None) as build,
        ):
            self.assertIsNone(
                ts_shared.build_shared_modules(
                    self.repo.root, self.layers, database, files
                )
            )
        return build

    def test_only_a_borrowing_file_builds_every_interface(self):
        self.repo.plant("src/synth/a.cpp", "int a;\n")
        self.repo.plant("src/synth/c.cpp", "int c;\n")
        self.assertFalse(self.build(["src/synth/a.cpp"]).call_args.kwargs["borrowing"])
        self.assertTrue(
            self.build(["src/synth/a.cpp", "src/synth/c.cpp"]).call_args.kwargs[
                "borrowing"
            ]
        )


class KeptIncluders(RepoCase):
    """includes_reach.kept_includers(): one commit's gates read the include graph once."""

    def graph(self, tree):
        scope = ["src/deluge/a.cpp", "src/lib/a.h"]
        return rc.kept_includers(
            self.repo.root, self.layers, scope, (), tree, self.repo.root / "kept"
        )

    def setUp(self):
        super().setUp()
        self.repo.plant("src/lib/a.h", "")
        self.repo.plant("src/deluge/a.cpp", "#include <lib/a.h>\n")
        self.expected = {"src/lib/a.h": {"src/deluge/a.cpp"}}

    def test_a_second_gate_reads_the_kept_graph(self):
        self.assertEqual(self.graph("t"), self.expected)
        with mock.patch.object(rc, "includers", side_effect=AssertionError):
            self.assertEqual(self.graph("t"), self.expected)

    def test_a_changed_file_another_tree_or_none_reads_again(self):
        self.graph("t")
        with mock.patch.object(rc, "includers", return_value={}) as read:
            self.graph("u")
            self.graph(None)
            self.repo.plant("src/deluge/a.cpp", "int changed;\n")
            self.graph("t")
        self.assertEqual(read.call_count, 3)


class ClangdSync(unittest.TestCase):
    def test_clangd_judges_includes_as_the_gate_does(self):
        cfg = sc.load(REPO_ROOT / "scripts" / "includes.toml")
        diagnostics = yaml.safe_load((REPO_ROOT / ".clangd").read_text())["Diagnostics"]
        self.assertEqual(diagnostics["MissingIncludes"], "Strict")
        self.assertEqual(diagnostics["UnusedIncludes"], "Strict")
        includes = diagnostics["Includes"]
        self.assertIs(includes["AnalyzeAngledIncludes"], True)
        self.assertEqual(
            tuple(includes["IgnoreHeader"] or ()), cfg.ignore_headers_for("c++")
        )


if __name__ == "__main__":
    unittest.main()
