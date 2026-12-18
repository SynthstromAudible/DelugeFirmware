"""Tests for std_prelude: the force-included header that imports std and empties later standard includes."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import std_prelude as sp


class Library:
    """A fake libstdc++ include directory and the depfile of a compile of std.cc."""

    def __init__(self, root: Path, headers: dict[str, str], parsed: list[str]):
        self.root = root / "include"
        for name, text in headers.items():
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        self.deps = root / "std.d"
        self.deps.write_text(
            "std.o: std.cppm \\\n  "
            + " \\\n  ".join(str(self.root / p) for p in parsed)
            + "\n"
        )

    def prelude(self) -> str:
        return sp.prelude(self.deps, self.root)


def guarded(name: str, body: str = "") -> str:
    return f"// {name}\n\n#ifndef _G_{name.upper()}\n#define _G_{name.upper()} 1\n{body}#endif\n"


class Prelude(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.tmp = Path(self.dir.name)

    def tearDown(self):
        self.dir.cleanup()

    def test_it_imports_std_outside_module_units_only_and_not_std_compat(self):
        text = Library(self.tmp, {"vector": guarded("vector")}, ["vector"]).prelude()
        self.assertIn("#ifndef DELUGE_MODULE_UNIT\nimport std;\n", text)
        self.assertNotIn("std.compat", text)
        self.assertTrue(text.rstrip().endswith("#endif"))

    def test_every_compile_sees_the_library_as_one_optimisation_level_builds_it(self):
        text = Library(self.tmp, {"vector": guarded("vector")}, ["vector"]).prelude()
        self.assertLess(
            text.index("#undef __OPTIMIZE_SIZE__\n"),
            text.index("#ifndef DELUGE_MODULE_UNIT"),
        )

    def test_the_import_repeats_on_every_inclusion_and_the_rest_runs_once(self):
        text = Library(self.tmp, {"vector": guarded("vector")}, ["vector"]).prelude()
        self.assertNotIn("#pragma once", text)
        self.assertLess(
            text.index("import std;"),
            text.index("#ifndef DELUGE_STD_PRELUDE\n#define DELUGE_STD_PRELUDE\n"),
        )
        self.assertLess(
            text.index("#define DELUGE_STD_PRELUDE\n"),
            text.index("#include <bits/c++config.h>"),
        )

    def test_a_parsed_public_header_has_its_guard_defined(self):
        text = Library(self.tmp, {"vector": guarded("vector")}, ["vector"]).prelude()
        self.assertIn("#define _G_VECTOR 1\n", text)

    def test_a_public_header_reached_only_through_another_header_is_guarded(self):
        lib = Library(
            self.tmp,
            {"bits/stdc++.h": "#include <vector>\n", "vector": guarded("vector")},
            ["bits/stdc++.h", "vector"],
        )
        self.assertIn("#define _G_VECTOR 1\n", lib.prelude())

    def test_a_header_the_module_did_not_parse_keeps_its_guard_unset(self):
        lib = Library(
            self.tmp,
            {"vector": guarded("vector"), "thread": guarded("thread")},
            ["vector"],
        )
        self.assertNotIn("_G_THREAD", lib.prelude())

    def test_internal_and_non_standard_headers_keep_their_guards_unset(self):
        lib = Library(
            self.tmp,
            {
                "vector": guarded("vector", "#include <bits/move.h>\n"),
                "bits/move.h": guarded("move"),
                "cxxabi.h": guarded("cxxabi"),
            },
            ["vector", "bits/move.h", "cxxabi.h"],
        )
        text = lib.prelude()
        self.assertNotIn("_G_MOVE", text)
        self.assertNotIn("_G_CXXABI", text)

    def test_a_header_without_a_guard_stays_textual(self):
        text = Library(
            self.tmp, {"cassert": "#include <assert.h>\n"}, ["cassert"]
        ).prelude()
        self.assertNotIn("assert", text)

    def test_a_c_wrapper_brings_its_c_header_and_its_undefs(self):
        cmath = guarded(
            "cmath",
            "#include_next <math.h>\n#undef isnan\n#undef _GLIBCXX_INCLUDE_NEXT_C_HEADERS\n",
        )
        text = Library(self.tmp, {"cmath": cmath}, ["cmath"]).prelude()
        self.assertIn("#if __has_include(<math.h>)\n#include <math.h>\n#endif\n", text)
        self.assertIn("#undef isnan\n", text)
        self.assertEqual(text.count("#undef _GLIBCXX_INCLUDE_NEXT_C_HEADERS"), 1)
        self.assertLess(text.index("#include <math.h>"), text.index("#define _G_CMATH"))
        self.assertLess(
            text.index("#define _GLIBCXX_INCLUDE_NEXT_C_HEADERS"),
            text.index("#include <math.h>"),
        )

    def test_a_c_named_header_that_wraps_no_c_header_brings_none(self):
        chrono = guarded("chrono", "#include <bits/chrono.h>\n#undef minor\n")
        text = Library(self.tmp, {"chrono": chrono}, ["chrono"]).prelude()
        self.assertNotIn("hrono.h", text)
        self.assertNotIn("#undef minor", text)

    def test_the_c_headers_follow_the_imports_and_the_configuration(self):
        cmath = guarded("cmath", "#include_next <math.h>\n")
        text = Library(self.tmp, {"cmath": cmath}, ["cmath"]).prelude()
        self.assertLess(
            text.index("import std;"), text.index("#include <bits/c++config.h>")
        )
        self.assertLess(
            text.index("#include <version>"), text.index("#include <math.h>")
        )


class Depfile(unittest.TestCase):
    def test_continuations_and_escaped_spaces(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "x.d"
            path.write_text("x.o: /a/b \\\n  /c/d\\ e /f/../g\n")
            self.assertEqual(
                sp.depfile_paths(path), {Path("/a/b"), Path("/c/d e"), Path("/g")}
            )


class LibcxxPrelude(unittest.TestCase):
    """libc++: its configuration is <__config>, and its C wrappers (<stdio.h> beside <cstdio>) clean up after the C
    library themselves."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.tmp = Path(self.dir.name)

    def tearDown(self):
        self.dir.cleanup()

    def library(self) -> Library:
        return Library(
            self.tmp,
            {
                "__config": "#ifndef _LIBCPP___CONFIG\n#define _LIBCPP___CONFIG\n#endif\n",
                "vector": "#ifndef _LIBCPP_VECTOR\n#define _LIBCPP_VECTOR\n#endif\n",
                "cstdio": "#ifndef _LIBCPP_CSTDIO\n#define _LIBCPP_CSTDIO\n#include <stdio.h>\n#undef getc\n#endif\n",
                "stdio.h": "#include_next <stdio.h>\n",
            },
            ["__config", "vector", "cstdio", "stdio.h"],
        )

    def test_it_takes_libcxx_configuration_and_not_libstdcxx(self):
        text = self.library().prelude()
        self.assertIn("#include <__config>\n#include <version>\n", text)
        self.assertNotIn("c++config", text)
        self.assertNotIn("_GLIBCXX", text)

    def test_the_c_headers_come_in_before_the_guards_and_the_public_guards_are_set(
        self,
    ):
        text = self.library().prelude()
        self.assertIn("#include <stdio.h>", text)
        self.assertIn("#define _LIBCPP_VECTOR\n", text)
        self.assertIn("#define _LIBCPP_CSTDIO\n", text)
        self.assertLess(
            text.index("#include <stdio.h>"), text.index("#define _LIBCPP_CSTDIO")
        )
        self.assertIn("#undef getc", text)


if __name__ == "__main__":
    unittest.main()
