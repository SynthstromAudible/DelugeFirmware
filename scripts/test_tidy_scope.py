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

import fcntl
import json
import shlex
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import check_tidy
import tidy_scope as ts
from test_check_layers import TABLE, Repo


def make_modules(build: str) -> None:
    """Every module file the maps under @p build name, made as a build would make them."""
    for modmap in Path(build).rglob("*.modmap"):
        for line in modmap.read_text().splitlines():
            for arg in shlex.split(line):
                if arg.startswith("-fmodule-file="):
                    module = Path(build) / arg.split("=", 2)[2]
                    module.parent.mkdir(parents=True, exist_ok=True)
                    module.write_text("")


class Scope(unittest.TestCase):
    def setUp(self):
        self.repo = Repo()
        self.config = self.repo.config()

    def tearDown(self):
        self.repo.close()

    def test_a_library_file_is_in_scope(self):
        self.assertTrue(ts.in_scope(self.config, self.repo.root, "src/lib/a.h"))

    def test_a_module_interface_is_in_scope(self):
        self.assertTrue(ts.in_scope(self.config, self.repo.root, "src/lib/m.cppm"))

    def test_the_legacy_tree_is_not(self):
        self.assertFalse(ts.in_scope(self.config, self.repo.root, "src/deluge/a.cpp"))

    def test_a_src_root_file_is_not(self):
        self.assertFalse(ts.in_scope(self.config, self.repo.root, "src/definitions.h"))

    def test_vendor_segments_are_not(self):
        for path in ("src/lib/third_party/x.h", "src/lib/sub/third_party/y.h"):
            self.assertFalse(ts.in_scope(self.config, self.repo.root, path), path)

    def test_only_c_family_suffixes(self):
        self.assertFalse(ts.in_scope(self.config, self.repo.root, "src/lib/notes.md"))
        self.assertFalse(ts.in_scope(self.config, self.repo.root, "src/lib/crate.rs"))

    def test_a_directory_the_table_does_not_list_is_not(self):
        self.assertFalse(ts.in_scope(self.config, self.repo.root, "src/stray/a.h"))

    def test_a_crates_c_abi_header_is_not(self):
        self.repo.plant("src/lib/crate/Cargo.toml", "[package]\n")
        self.assertFalse(
            ts.in_scope(
                self.config, self.repo.root, "src/lib/crate/include/deluge_lib_crate.h"
            )
        )

    def test_a_crates_build_output_is_not(self):
        self.repo.plant("src/lib/crate/Cargo.toml", "[package]\n")
        self.assertFalse(
            ts.in_scope(self.config, self.repo.root, "src/lib/crate/target/gen.h")
        )

    def test_an_include_directory_of_a_cpp_library_is(self):
        self.assertTrue(
            ts.in_scope(self.config, self.repo.root, "src/lib/include/lib/api.h")
        )

    def test_the_platform_directory_is_not(self):
        repo = Repo(TABLE + '\n[[directory]]\npath = "platform"\n')
        try:
            self.assertFalse(
                ts.in_scope(
                    repo.config(), repo.root, "src/platform/host/compat/arm_neon.h"
                )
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


class Binary(unittest.TestCase):
    """Which clang-tidy the gates run: the one beside the compiler the compile database names, at its version."""

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def fake(self, rel: str, banner: str) -> str:
        path = self.dir / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(f"#!/bin/sh\necho '{banner}'\n")
        path.chmod(0o755)
        return str(path)

    def link(self, rel: str, target: str) -> str:
        path = self.dir / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.symlink_to(target)
        return str(path)

    def test_the_tidy_beside_the_compiler_wins_over_clang_tidy_env(self):
        chosen = self.fake("env/clang-tidy", "LLVM version 23.1.0")
        compiler = self.fake("llvm/clang++", "clang version 23.1.5")
        beside = self.fake("llvm/clang-tidy", "LLVM version 23.1.5")
        self.assertEqual(ts.find_tidy({"CLANG_TIDY": chosen}, compiler, None), beside)

    def test_clang_tidy_env_serves_a_compiler_with_none_beside_it(self):
        chosen = self.fake("env/clang-tidy", "LLVM version 23.1.0")
        compiler = self.fake("atfe/clang++", "clang version 23.1.0")
        on_path = self.fake("path/clang-tidy", "LLVM version 23.1.5")
        self.assertEqual(
            ts.find_tidy({"CLANG_TIDY": chosen}, compiler, on_path), chosen
        )

    def test_each_tree_judges_with_the_tidy_beside_its_own_compiler(self):
        host = self.fake("usr/bin/clang++", "clang version 23.1.5")
        host_tidy = self.fake("usr/bin/clang-tidy", "LLVM version 23.1.5")
        device = self.fake("atfe/bin/clang++", "clang version 23.1.0")
        device_tidy = self.fake("atfe/bin/clang-tidy", "LLVM version 23.1.0")
        entry = lambda compiler: {
            "directory": "/b",
            "file": "/r/x.cpp",
            "arguments": [compiler, "-c", "x.cpp"],
        }
        self.assertEqual(ts.tidy_for(entry(host)), host_tidy)
        self.assertEqual(ts.tidy_for(entry(device)), device_tidy)

    def test_the_tidy_beside_the_compiler(self):
        compiler = self.fake("llvm/clang++", "clang version 23.1.5")
        beside = self.fake("llvm/clang-tidy", "LLVM version 23.1.5")
        on_path = self.fake("path/clang-tidy", "LLVM version 23.1.4")
        self.assertEqual(ts.find_tidy({}, compiler, on_path), beside)

    def test_a_versioned_compiler_takes_the_tidy_of_its_version(self):
        compiler = self.fake("usr/bin/clang++-23", "clang version 23.1.5")
        versioned = self.fake("usr/bin/clang-tidy-23", "LLVM version 23.1.5")
        self.fake("usr/bin/clang-tidy", "LLVM version 22.1.0")
        self.assertEqual(ts.find_tidy({}, compiler, None), versioned)

    def test_a_linked_compiler_is_followed_to_its_installation(self):
        real = self.fake("llvm-23/bin/clang++", "clang version 23.1.5")
        tidy = self.fake("llvm-23/bin/clang-tidy", "LLVM version 23.1.5")
        compiler = self.link("ci-bin/clang++", real)
        self.assertEqual(ts.find_tidy({}, compiler, None), tidy)

    def test_the_path_tidy_when_none_is_beside_the_compiler(self):
        compiler = self.fake("llvm/clang++", "clang version 23.1.5")
        on_path = self.fake("path/clang-tidy", "LLVM version 23.1.5")
        self.assertEqual(ts.find_tidy({}, compiler, on_path), on_path)

    def test_the_compiler_is_the_database_s_first_command_word_past_a_launcher(self):
        db = [
            {
                "directory": "/b",
                "file": "/r/x.cpp",
                "command": "/usr/bin/ccache /opt/llvm/bin/clang++ -c /r/x.cpp",
            }
        ]
        self.assertEqual(ts.compiler_of(db), "/opt/llvm/bin/clang++")
        db = [
            {
                "directory": "/b",
                "file": "/r/x.cpp",
                "arguments": ["clang++", "-c", "/r/x.cpp"],
            }
        ]
        self.assertEqual(ts.compiler_of(db), "clang++")

    def test_a_tidy_at_the_compiler_s_version_and_major_passes(self):
        compiler = self.fake("llvm/clang++", f"clang version {ts.TIDY_MIN_MAJOR}.1.5")
        tidy = self.fake("llvm/clang-tidy", f"LLVM version {ts.TIDY_MIN_MAJOR}.1.5")
        self.assertIsNone(ts.version_problem(tidy, compiler))

    def test_a_tidy_at_another_version_than_the_compiler_is_refused(self):
        compiler = self.fake("llvm/clang++", f"clang version {ts.TIDY_MIN_MAJOR}.1.5")
        tidy = self.fake("other/clang-tidy", f"LLVM version {ts.TIDY_MIN_MAJOR}.1.4")
        self.assertIn("does not match the compiler", ts.version_problem(tidy, compiler))

    def test_a_tidy_of_a_newer_major_passes(self):
        newer = ts.TIDY_MIN_MAJOR + 1
        compiler = self.fake("llvm/clang++", f"clang version {newer}.0.0")
        tidy = self.fake("llvm/clang-tidy", f"LLVM version {newer}.0.0")
        self.assertIsNone(ts.version_problem(tidy, compiler))

    def test_a_tidy_of_an_older_major_is_refused(self):
        older = ts.TIDY_MIN_MAJOR - 1
        compiler = self.fake("llvm/clang++", f"clang version {older}.1.0")
        tidy = self.fake("llvm/clang-tidy", f"LLVM version {older}.1.0")
        self.assertIn(
            f"clang-tidy {ts.TIDY_MIN_MAJOR} or newer",
            ts.version_problem(tidy, compiler),
        )

    def test_a_missing_tidy_is_refused(self):
        compiler = self.fake("llvm/clang++", "clang version 23.1.5")
        self.assertIn(
            "not found", ts.version_problem(str(self.dir / "nothing"), compiler)
        )


class Command(unittest.TestCase):
    def test_clang_never_stops_at_its_error_limit(self):
        # error-level warnings past clang's default limit of 20 would stop the file being judged
        command = ts.tidy_command(Path("/r"), "src/lib/a.cpp", ["-DX"], None, None)
        self.assertIn("--extra-arg=-ferror-limit=0", command)

    def test_a_header_is_read_as_a_cpp_header(self):
        command = ts.tidy_command(Path("/r"), "src/lib/a.h", ["-DX"], "-*,x", None)
        self.assertEqual(command[-3:], ["-x", "c++-header", "-DX"])
        self.assertIn("--checks=-*,x", command)


class Checks(unittest.TestCase):
    def test_general_checks_turn_off_every_shape_check_and_its_aliases(self):
        turned_off = set(ts.general_checks().split(","))
        for check in (
            *ts.SHAPE_CHECKS,
            "cppcoreguidelines-avoid-c-arrays",
            "hicpp-avoid-c-arrays",
        ):
            self.assertIn("-" + check, turned_off)

    def test_an_alias_names_its_shape_check(self):
        self.assertEqual(
            ts.shape_check_of("cppcoreguidelines-avoid-c-arrays"),
            "modernize-avoid-c-arrays",
        )
        self.assertEqual(
            ts.shape_check_of("hicpp-avoid-c-arrays"), "modernize-avoid-c-arrays"
        )
        self.assertEqual(
            ts.shape_check_of("modernize-avoid-c-arrays"), "modernize-avoid-c-arrays"
        )
        self.assertIsNone(ts.shape_check_of("modernize-use-nodiscard"))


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

    def test_an_error_without_a_location_is_an_error(self):
        out = "error: no such file or directory: '/r/src/lib/gone.h' [clang-diagnostic-error]\n"
        self.assertEqual(len(ts.parse_findings(out, self.repo, "src/lib/a.h")[1]), 1)

    def test_error_while_processing_after_error_level_warnings_is_not_an_error(self):
        # clang-tidy prints it after any error-level diagnostic, including a warning a flag raises to an error,
        # which does not stop the file being judged
        out = (
            f"{self.abs('src/lib/a.h')}:9:1: error: missing field 'x' initializer "
            "[clang-diagnostic-missing-designated-field-initializers]\n"
            "Error while processing /r/src/lib/a.h.\n"
        )
        self.assertEqual(ts.parse_findings(out, self.repo, "src/lib/a.h")[1], [])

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

    def test_an_assembly_entry_is_never_borrowed(self):
        db = [
            {
                "directory": "/b/asm",
                "file": "/r/src/lib/k.s",
                "arguments": ["cc", "-x", "assembler", "-c", "/r/src/lib/k.s"],
            },
            {
                "directory": "/b/cpp",
                "file": "/r/build/lib_unity/unity_0_cxx.cxx",
                "output": "src/lib/CMakeFiles/lib.dir/Debug/unity_0_cxx.cxx.o",
                "arguments": [
                    "cc",
                    "-DCPP",
                    "-c",
                    "/r/build/lib_unity/unity_0_cxx.cxx",
                ],
            },
        ]
        self.assertEqual(ts.flags_for(db, self.config, "src/lib/a.h")[0], "/b/cpp")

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

    def module_entry(self, build: str, config: str, name: str) -> dict:
        return {
            "directory": build,
            "file": f"/r/src/lib/{name}",
            "arguments": [
                "cc",
                f"-D{config}",
                f"@{config}/{name}.o.modmap",
                "-c",
                f"/r/src/lib/{name}",
            ],
        }

    def test_a_module_unit_takes_its_own_entry_whose_module_map_is_built(self):
        with tempfile.TemporaryDirectory() as build:
            (Path(build) / "Release").mkdir()
            (Path(build) / "Release" / "m.cpp.o.modmap").write_text("")
            db = [
                {
                    "directory": "/b/lib",
                    "file": "/r/src/lib/x.cpp",
                    "arguments": ["cc", "-DLIB", "-c", "/r/src/lib/x.cpp"],
                },
                self.module_entry(build, "Debug", "m.cpp"),
                self.module_entry(build, "Release", "m.cpp"),
            ]
            directory, flags = ts.flags_for(db, self.config, "src/lib/m.cpp")
        self.assertEqual(directory, build)
        self.assertEqual(flags, ["-DRelease", "@Release/m.cpp.o.modmap"])

    def test_an_own_entry_whose_map_is_not_built_takes_every_module_its_configuration_built(
        self,
    ):
        with tempfile.TemporaryDirectory() as build:
            maps = Path(build) / "lib" / "Debug"
            maps.mkdir(parents=True)
            (maps / "x.cpp.o.modmap").write_text('-fmodule-file="m=lib/Debug/m.pcm"\n')
            entry = self.module_entry(build, "Debug", "m.cpp")
            entry["arguments"][3:3] = ["-o", "app/Debug/m.cpp.o"]
            ts.built_modules.cache_clear()
            make_modules(build)
            directory, flags = ts.flags_for([entry], self.config, "src/lib/m.cpp")
        self.assertEqual(directory, build)
        self.assertEqual(flags, ["-DDebug", "-fmodule-file=m=lib/Debug/m.pcm"])

    def test_a_module_interface_is_not_passed_as_an_input_twice(self):
        with tempfile.TemporaryDirectory() as build:
            (Path(build) / "Debug").mkdir()
            (Path(build) / "Debug" / "m.cppm.o.modmap").write_text("")
            db = [self.module_entry(build, "Debug", "m.cppm")]
            _, flags = ts.flags_for(db, self.config, "src/lib/m.cppm")
        self.assertEqual(flags, ["-DDebug", "@Debug/m.cppm.o.modmap"])

    def test_a_borrowed_entry_takes_every_module_its_configuration_built(self):
        with tempfile.TemporaryDirectory() as build:
            maps = Path(build) / "lib" / "Debug"
            maps.mkdir(parents=True)
            (maps / "a.cpp.o.modmap").write_text('-fmodule-file="m=lib/Debug/m.pcm"\n')
            (maps / "b.cpp.o.modmap").write_text(
                '-fmodule-file="m=lib/Debug/m.pcm"\n-fmodule-file="m:p=lib/Debug/m-p.pcm"\n'
            )
            other = Path(build) / "lib" / "Release"
            other.mkdir(parents=True)
            (other / "a.cpp.o.modmap").write_text(
                '-fmodule-file="m=lib/Release/m.pcm"\n'
            )
            db = [
                {
                    "directory": build,
                    "file": "/r/src/lib/x.cpp",
                    "arguments": [
                        "cc",
                        "-DLIB",
                        "-o",
                        "lib/Debug/x.cpp.o",
                        "-c",
                        "/r/src/lib/x.cpp",
                    ],
                }
            ]
            make_modules(build)
            _, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(
            flags,
            [
                "-DLIB",
                "-fmodule-file=m=lib/Debug/m.pcm",
                "-fmodule-file=m:p=lib/Debug/m-p.pcm",
            ],
        )

    def test_a_module_the_entry_names_keeps_the_entrys_file(self):
        # A tree builds std more than once (Thumb and ARM on the device): the entry's own flag names the one that
        # loads into its compile, so another map's std never joins it.
        with tempfile.TemporaryDirectory() as build:
            maps = Path(build) / "lib" / "Debug"
            maps.mkdir(parents=True)
            (maps / "a.cpp.o.modmap").write_text(
                '-fmodule-file="std=arm/std.pcm"\n-fmodule-file="m=lib/Debug/m.pcm"\n'
            )
            db = [
                {
                    "directory": build,
                    "file": "/r/src/lib/x.cpp",
                    "arguments": [
                        "cc",
                        "-fmodule-file=std=thumb/std.pcm",
                        "-o",
                        "lib/Debug/x.cpp.o",
                        "-c",
                        "/r/src/lib/x.cpp",
                    ],
                }
            ]
            make_modules(build)
            _, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(
            flags,
            ["-fmodule-file=std=thumb/std.pcm", "-fmodule-file=m=lib/Debug/m.pcm"],
        )

    def test_a_borrowed_entry_takes_its_own_targets_modules_first(self):
        # CMake builds std once per set of language options: a target's own maps name the one that loads into its
        # compiles, whatever another target's name first.
        with tempfile.TemporaryDirectory() as build:
            for target, mode in (("arm_lib", "arm"), ("thumb_lib", "thumb")):
                maps = Path(build) / "lib" / "CMakeFiles" / f"{target}.dir" / "Debug"
                maps.mkdir(parents=True)
                (maps / "a.cpp.o.modmap").write_text(
                    f'-fmodule-file="std={mode}/std.bmi"\n'
                )
            db = [
                {
                    "directory": build,
                    "file": "/r/src/lib/x.cpp",
                    "arguments": [
                        "cc",
                        "-o",
                        "lib/CMakeFiles/thumb_lib.dir/Debug/x.cpp.o",
                        "-c",
                        "/r/src/lib/x.cpp",
                    ],
                }
            ]
            ts.built_modules.cache_clear()
            make_modules(build)
            _, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(flags, ["-fmodule-file=std=thumb/std.bmi"])

    def test_a_borrowed_entry_takes_modules_built_in_its_own_instruction_set(self):
        # A library built in ARM mode (-marm after the tree's -mthumb) gets its own synthesized BMI of each module it
        # imports; a Thumb file borrowing an entry whose target has built no maps yet must not load it.
        with tempfile.TemporaryDirectory() as build:
            db = []
            for target, flag in (("arm_lib", "-marm"), ("thumb_lib", "-mthumb")):
                maps = Path(build) / "lib" / "CMakeFiles" / f"{target}.dir" / "Debug"
                maps.mkdir(parents=True)
                (maps / "a.cpp.o.modmap").write_text(
                    f'-fmodule-file="m={target}/m.bmi"\n'
                )
                db.append(
                    {
                        "directory": build,
                        "file": f"/r/src/other/{target}.cpp",
                        "arguments": [
                            "cc",
                            "-mthumb",
                            flag,
                            f"@lib/CMakeFiles/{target}.dir/Debug/a.cpp.o.modmap",
                            "-o",
                            f"lib/CMakeFiles/{target}.dir/Debug/a.cpp.o",
                            "-c",
                            f"/r/src/other/{target}.cpp",
                        ],
                    }
                )
            db.insert(
                0,
                {
                    "directory": build,
                    "file": "/r/src/lib/x.cpp",
                    "arguments": [
                        "cc",
                        "-mthumb",
                        "-o",
                        "lib/CMakeFiles/own_lib.dir/Debug/x.cpp.o",
                        "-c",
                        "/r/src/lib/x.cpp",
                    ],
                },
            )
            (Path(build) / "compile_commands.json").write_text(json.dumps(db))
            ts.built_modules.cache_clear()
            ts.map_instruction_sets.cache_clear()
            make_modules(build)
            _, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(flags, ["-mthumb", "-fmodule-file=m=thumb_lib/m.bmi"])

    def own_interface_tree(self, build: str) -> None:
        """An ARM-mode library fp_lib that builds a module m none of its own units imports, so no map names its BMI,
        with the Thumb synthesized copy an importer's map names. Laid out as CMake writes it: CXXModules.json at the
        top of the target's configuration directory, each unit's map under its source's path."""
        own = Path(build) / "dsp" / "CMakeFiles" / "fp_lib.dir" / "Debug"
        synth = Path(build) / "dsp" / "CMakeFiles" / "fp_lib@synth_0.dir" / "Debug"
        (own / "fp").mkdir(parents=True)
        synth.mkdir(parents=True)
        (own / "fp" / "a.cppm.obj.modmap").write_text(
            '-x c++-module\n-fmodule-output="dsp/CMakeFiles/fp_lib.dir/Debug/n.pcm"\n'
        )
        (own / "m.pcm").write_text("")
        (own / "CXXModules.json").write_text(
            json.dumps(
                {"modules": {"m": {"bmi": str(own / "m.pcm"), "is-private": False}}}
            )
        )
        (synth / "m.bmi.modmap").write_text(
            '-fmodule-file="m=dsp/CMakeFiles/fp_lib@synth_0.dir/Debug/m.bmi"\n'
        )
        (synth / "m.bmi").write_text("")
        db = [
            {
                "directory": build,
                "file": "/r/src/dsp/fp/a.cppm",
                "arguments": [
                    "cc",
                    "-mthumb",
                    "-marm",
                    "@dsp/CMakeFiles/fp_lib.dir/Debug/fp/a.cppm.obj.modmap",
                    "-o",
                    "x.o",
                    "-c",
                    "/r/src/dsp/fp/a.cppm",
                ],
            }
        ]
        (Path(build) / "compile_commands.json").write_text(json.dumps(db))
        ts.built_modules.cache_clear()
        ts.map_instruction_sets.cache_clear()

    def test_a_targets_own_interface_no_map_imports_is_still_its_own(self):
        # A file borrowing another target's ARM entry takes fp_lib's own BMI of m (its CXXModules.json names it, in
        # the entry's instruction set), not the Thumb copy.
        with tempfile.TemporaryDirectory() as build:
            self.own_interface_tree(build)
            self.assertEqual(
                ts.built_modules(build, "Debug", None, "arm"),
                ["-fmodule-file=m=dsp/CMakeFiles/fp_lib.dir/Debug/m.pcm"],
            )

    def test_a_thumb_file_takes_the_synthesized_copy_over_an_arm_targets_own(self):
        # The same tree for a Thumb file: fp_lib's own BMI is ARM, so the synthesized copy (no entry names its set)
        # comes first.
        with tempfile.TemporaryDirectory() as build:
            self.own_interface_tree(build)
            self.assertEqual(
                ts.built_modules(build, "Debug", None, "thumb"),
                ["-fmodule-file=m=dsp/CMakeFiles/fp_lib@synth_0.dir/Debug/m.bmi"],
            )

    def test_a_nested_build_tree_lends_no_modules(self):
        with tempfile.TemporaryDirectory() as build:
            own = Path(build) / "lib" / "Debug"
            own.mkdir(parents=True)
            (own / "a.cpp.o.modmap").write_text('-fmodule-file="m=lib/Debug/m.pcm"\n')
            nested = Path(build) / "test-host"
            (nested / "libs" / "Debug").mkdir(parents=True)
            (nested / "CMakeCache.txt").write_text("")
            (nested / "libs" / "Debug" / "b.cpp.o.modmap").write_text(
                '-fmodule-file="n=libs/Debug/n.pcm"\n'
            )
            ts.built_modules.cache_clear()
            make_modules(build)
            self.assertEqual(
                ts.built_modules(build, "Debug"), ["-fmodule-file=m=lib/Debug/m.pcm"]
            )

    def test_a_module_no_build_has_made_is_passed_over_for_one_that_is_built(self):
        # A synthesized target's own map (std's for a set of flags) names its BMI before anything has built it: a file
        # that borrows takes the next map's copy of that module, one the build has made.
        with tempfile.TemporaryDirectory() as build:
            unbuilt = Path(build) / "base" / "std@synth_0.dir" / "Debug"
            built = Path(build) / "base" / "std@synth_1.dir" / "Debug"
            unbuilt.mkdir(parents=True)
            built.mkdir(parents=True)
            (unbuilt / "std.bmi.modmap").write_text(
                '-fmodule-file="std=base/std@synth_0.dir/Debug/std.bmi"\n'
            )
            (built / "std.bmi.modmap").write_text(
                '-fmodule-file="std=base/std@synth_1.dir/Debug/std.bmi"\n'
            )
            (built / "std.bmi").write_text("")
            ts.built_modules.cache_clear()
            self.assertEqual(
                ts.built_modules(build, "Debug"),
                ["-fmodule-file=std=base/std@synth_1.dir/Debug/std.bmi"],
            )

    def test_a_borrowed_entry_leaves_its_module_map_behind(self):
        db = [self.module_entry("/b/lib", "Debug", "m.cpp")]
        _, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(flags, ["-DDebug"])


class CommandWords(unittest.TestCase):
    """map_words(): the words of a compile command that name a module map or an instruction set, as shlex reads them."""

    def test_agrees_with_shlex(self):
        for command in (
            'cc -mthumb -DX=\\"Debug\\" @a/b.cpp.o.modmap -c b.cpp',
            'cc -marm -mthumb "@a b/c.cpp.o.modmap" -c c.cpp',
            "cc '-marm' @a\\ b/c.cpp.o.modmap -c c.cpp",
            "cc -c c.cpp",
        ):
            words = shlex.split(command)
            self.assertEqual(
                ts.map_words({"command": command}),
                [w for w in words if w in ("-marm", "-mthumb") or ts.is_module_map(w)],
            )


class TreeLock(unittest.TestCase):
    """A build in a tree holds its .build.lock, as dbt's builds do, so two processes never build one tree at once."""

    def test_a_build_runs_holding_the_trees_lock(self):
        with tempfile.TemporaryDirectory() as tree:
            held = []

            def run(command, **kwargs):
                with open(Path(tree) / ".build.lock", "w") as other:
                    try:
                        fcntl.flock(other, fcntl.LOCK_EX | fcntl.LOCK_NB)
                        held.append(False)
                    except BlockingIOError:
                        held.append(True)
                return subprocess.CompletedProcess(command, 0, "", "")

            with mock.patch.object(ts, "cmake_of", return_value="cmake"):
                self.assertIsNone(ts._build(tree, "Debug", ["--", "x"], run))
            self.assertEqual(held, [True])


class CurrentDatabase(unittest.TestCase):
    """current_database(): a tree's compile database as its build would have it now. A gate that read it before a
    changed CMakeLists.txt regenerated it would check against the build before: a file new since has no entry."""

    def test_the_tree_regenerates_holding_its_lock_before_the_database_is_read(self):
        with tempfile.TemporaryDirectory() as tree:
            database = Path(tree) / "compile_commands.json"
            database.write_text("[]")
            seen = []

            def run(command, **kwargs):
                with open(Path(tree) / ".build.lock", "w") as other:
                    try:
                        fcntl.flock(other, fcntl.LOCK_EX | fcntl.LOCK_NB)
                        locked = False
                    except BlockingIOError:
                        locked = True
                seen.append((command, locked))
                database.write_text('[{"file": "new.cpp"}]')
                return subprocess.CompletedProcess(command, 0, "", "")

            with mock.patch.object(ts, "cmake_of", return_value="cmake"):
                self.assertEqual(
                    ts.current_database(database, run), [{"file": "new.cpp"}]
                )
            self.assertEqual(
                seen,
                [(["cmake", "--build", tree, "--target", "build.ninja"], True)],
            )

    def test_a_missing_database_says_to_configure(self):
        with tempfile.TemporaryDirectory() as tree:
            problem = ts.current_database(Path(tree) / "compile_commands.json")
        self.assertIn("./dbt configure", problem)

    def test_a_failed_regeneration_is_the_problem(self):
        with tempfile.TemporaryDirectory() as tree:
            database = Path(tree) / "compile_commands.json"
            database.write_text("[]")

            def run(command, **kwargs):
                return subprocess.CompletedProcess(command, 1, "", "CMake Error: x")

            with mock.patch.object(ts, "cmake_of", return_value="cmake"):
                problem = ts.current_database(database, run)
        self.assertIn("CMake Error: x", problem)


class ModuleBuild(unittest.TestCase):
    """build_modules(): each checked entry's module map, then the modules the maps name: by path where ninja names the
    path (std's, which belong to no target), else by the target whose objects make them (a library's)."""

    def setUp(self):
        ts._BUILT.clear()

    def entry(self, directory: str, file: str, output: str) -> dict:
        return {
            "directory": directory,
            "file": file,
            "arguments": ["cc", f"@{output}.modmap", "-o", output, "-c", file],
        }

    def tree(self, build: str) -> str:
        (Path(build) / "CMakeCache.txt").write_text(
            "CMAKE_COMMAND:INTERNAL=/tools/cmake\n"
        )
        return build

    def test_the_maps_then_the_modules_they_name_are_built(self):
        with tempfile.TemporaryDirectory() as build:
            self.tree(build)
            x = self.entry(
                build, "/r/src/lib/x.cpp", "lib/CMakeFiles/lib.dir/Debug/x.cpp.o"
            )
            c = {
                "directory": build,
                "file": "/r/src/lib/y.c",
                "arguments": ["cc", "-o", "lib/Debug/y.c.o", "-c", "y.c"],
            }
            calls = []

            def run(command, **kwargs):
                calls.append(command)
                out = ""
                if command[-1].endswith(".modmap"):  # the build writes the map
                    path = Path(build) / command[-1]
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(
                        '-fmodule-file="std=CMakeFiles/@std@synth_1.dir/Debug/a.bmi"\n'
                        '-fmodule-file="m:p=m/CMakeFiles/m.dir/Debug/m-p.pcm"\n'
                        '-fmodule-file="m=m/CMakeFiles/m.dir/Debug/m.pcm"\n'
                    )
                if command[-3:] == ["-t", "targets", "all"]:
                    out = "CMakeFiles/@std@synth_1.dir/Debug/a.bmi: CXX_COMPILER\nm/Debug/libm.a: LINK\n"
                return subprocess.CompletedProcess(command, 0, out, "")

            self.assertIsNone(ts.build_modules([x, x, c], run))
        build_ = ["/tools/cmake", "--build", build, "--config", "Debug"]
        self.assertEqual(
            calls,
            [
                build_ + ["--", "lib/CMakeFiles/lib.dir/Debug/x.cpp.o.modmap"],
                build_ + ["--", "-t", "targets", "all"],
                build_ + ["--", "CMakeFiles/@std@synth_1.dir/Debug/a.bmi"],
                build_ + ["--target", "m"],
            ],
        )

    def test_every_module_interface_of_the_configuration_is_compiled_once_first(self):
        # A file that borrows an entry may import any module its configuration builds (built_modules()), not only those
        # its entry's map names: on a fresh tree none is built until each module interface's object is compiled, which
        # writes its BMI (ninja orders their imports itself).
        with tempfile.TemporaryDirectory() as build:
            self.tree(build)
            x = self.entry(
                build, "/r/src/lib/x.cpp", "lib/CMakeFiles/lib.dir/Debug/x.cpp.o"
            )
            y = self.entry(
                build, "/r/src/lib/y.cpp", "lib/CMakeFiles/lib.dir/Debug/y.cpp.o"
            )
            calls = []

            def run(command, **kwargs):
                calls.append(command)
                out = ""
                if command[-1].endswith(".modmap"):
                    path = Path(build) / command[-1]
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(
                        '-fmodule-file="m=m/CMakeFiles/m.dir/Debug/m.pcm"\n'
                    )
                if command[-3:] == ["-t", "targets", "all"]:
                    out = (
                        "m/CMakeFiles/m.dir/Debug/m.cppm.o: CXX_COMPILER\n"
                        "m/CMakeFiles/m.dir/Debug/m-p.cppm.o: CXX_COMPILER\n"
                        "m/CMakeFiles/m.dir/Release/m.cppm.o: CXX_COMPILER\n"
                        "lib/CMakeFiles/lib.dir/Debug/x.cpp.o: CXX_COMPILER\n"
                    )
                return subprocess.CompletedProcess(command, 0, out, "")

            self.assertIsNone(ts.build_modules([x], run, borrowing=True))
            self.assertIsNone(ts.build_modules([y], run, borrowing=True))
        build_ = ["/tools/cmake", "--build", build, "--config", "Debug"]
        interfaces = build_ + [
            "--",
            "m/CMakeFiles/m.dir/Debug/m-p.cppm.o",
            "m/CMakeFiles/m.dir/Debug/m.cppm.o",
        ]
        self.assertEqual(calls.count(interfaces), 1)

    def test_the_interfaces_are_compiled_when_the_checked_maps_import_nothing(self):
        # A file that borrows an entry whose own source imports nothing may still import any module of its
        # configuration.
        with tempfile.TemporaryDirectory() as build:
            self.tree(build)
            x = self.entry(
                build, "/r/src/lib/x.cpp", "lib/CMakeFiles/lib.dir/Debug/x.cpp.o"
            )
            calls = []

            def run(command, **kwargs):
                calls.append(command)
                out = ""
                if command[-1].endswith(".modmap"):
                    path = Path(build) / command[-1]
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text("")
                if command[-3:] == ["-t", "targets", "all"]:
                    out = "m/CMakeFiles/m.dir/Debug/m.cppm.o: CXX_COMPILER\n"
                return subprocess.CompletedProcess(command, 0, out, "")

            self.assertIsNone(ts.build_modules([x], run, borrowing=True))
        build_ = ["/tools/cmake", "--build", build, "--config", "Debug"]
        self.assertIn(build_ + ["--", "m/CMakeFiles/m.dir/Debug/m.cppm.o"], calls)

    def test_only_the_interfaces_the_maps_name_are_compiled(self):
        # Each interface object's own map names the module it writes, so neither the library's other interfaces nor its
        # implementation is compiled.
        with tempfile.TemporaryDirectory() as build:
            self.tree(build)
            x = self.entry(
                build, "/r/src/lib/x.cpp", "lib/CMakeFiles/lib.dir/Debug/x.cpp.o"
            )
            calls = []

            def run(command, **kwargs):
                calls.append(command)
                out = ""
                if command[-1].endswith(".modmap"):
                    for path, text in {
                        command[
                            -1
                        ]: '-fmodule-file="m=m/CMakeFiles/m.dir/Debug/m.pcm"\n',
                        "m/CMakeFiles/m.dir/Debug/one.cppm.o.modmap": '-fmodule-output="m/CMakeFiles/m.dir/Debug/m.pcm"\n',
                        "m/CMakeFiles/m.dir/Debug/two.cppm.o.modmap": '-fmodule-output="m/CMakeFiles/m.dir/Debug/n.pcm"\n',
                    }.items():
                        full = Path(build) / path
                        full.parent.mkdir(parents=True, exist_ok=True)
                        full.write_text(text)
                if command[-3:] == ["-t", "targets", "all"]:
                    out = (
                        "m/CMakeFiles/m.dir/Debug/one.cppm.o: CXX_COMPILER\n"
                        "m/CMakeFiles/m.dir/Debug/two.cppm.o: CXX_COMPILER\n"
                        "m/CMakeFiles/m.dir/Release/one.cppm.o: CXX_COMPILER\n"
                    )
                return subprocess.CompletedProcess(command, 0, out, "")

            self.assertIsNone(ts.build_modules([x], run))
        build_ = ["/tools/cmake", "--build", build, "--config", "Debug"]
        self.assertEqual(
            calls[2:], [build_ + ["--", "m/CMakeFiles/m.dir/Debug/one.cppm.o"]]
        )

    def test_a_module_no_interface_map_names_builds_its_targets_interfaces(self):
        with tempfile.TemporaryDirectory() as build:
            known = {
                "m/CMakeFiles/m.dir/Debug/one.cppm.o",
                "m/CMakeFiles/m.dir/Debug/two.cppm.o",
                "k/CMakeFiles/k.dir/Debug/three.cppm.o",
            }
            self.assertEqual(
                ts.interface_objects(
                    build, "Debug", {"m/CMakeFiles/m.dir/Debug/m.pcm"}, known
                ),
                (
                    {
                        "m/CMakeFiles/m.dir/Debug/one.cppm.o",
                        "m/CMakeFiles/m.dir/Debug/two.cppm.o",
                    },
                    set(),
                ),
            )

    def test_what_is_built_is_not_built_again(self):
        with tempfile.TemporaryDirectory() as build:
            self.tree(build)
            x = self.entry(
                build, "/r/src/lib/x.cpp", "lib/CMakeFiles/lib.dir/Debug/x.cpp.o"
            )
            calls = []

            def run(command, **kwargs):
                calls.append(command)
                if command[-1].endswith(".modmap"):
                    path = Path(build) / command[-1]
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text("")
                return subprocess.CompletedProcess(command, 0, "", "")

            ts.build_modules([x], run)
            first = len(calls)
            ts.build_modules([x], run)
        self.assertEqual(len(calls), first)

    def test_a_single_configuration_tree_is_built_without_a_configuration(self):
        with tempfile.TemporaryDirectory() as build:
            self.tree(build)
            x = self.entry(build, "/r/src/lib/x.cpp", "lib/CMakeFiles/lib.dir/x.cpp.o")
            calls = []

            def run(command, **kwargs):
                calls.append(command)
                return subprocess.CompletedProcess(command, 0, "", "")

            self.assertIsNone(ts.build_modules([x], run))
        self.assertEqual(
            calls,
            [
                [
                    "/tools/cmake",
                    "--build",
                    build,
                    "--",
                    "lib/CMakeFiles/lib.dir/x.cpp.o.modmap",
                ],
            ],
        )

    def test_entries_without_a_module_map_build_nothing(self):
        db = [
            {
                "directory": "/b",
                "file": "/r/src/lib/x.cpp",
                "arguments": ["cc", "-o", "lib/Debug/x.o", "-c", "x.cpp"],
            }
        ]
        calls = []
        self.assertIsNone(
            ts.build_modules(db, lambda command, **kwargs: calls.append(command))
        )
        self.assertEqual(calls, [])

    def test_a_failed_build_says_so(self):
        x = self.entry("/b", "/r/src/lib/x.cpp", "lib/CMakeFiles/lib.dir/Debug/x.cpp.o")

        def run(command, **kwargs):
            return subprocess.CompletedProcess(command, 1, "", "error: boom\n")

        problem = ts.build_modules([x], run)
        self.assertIn("x.cpp.o.modmap", problem)
        self.assertIn("error: boom", problem)


class StagedLines(unittest.TestCase):
    def test_a_staged_file_that_is_not_utf8_does_not_stop_the_diff_being_read(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)

            def git(*args: str) -> None:
                subprocess.run(
                    ["git", *args], cwd=root, check=True, capture_output=True
                )

            git("init", "-q")
            (root / "golden.txt").write_bytes(b"popup D\x81-2 MAJOR\n")
            (root / "lib.cpp").write_text("int a;\nint b;\n")
            git("add", "-A")
            saved = check_tidy.REPO, check_tidy._STAGED
            check_tidy.REPO, check_tidy._STAGED = root, None
            try:
                self.assertEqual(check_tidy.staged_lines("lib.cpp"), [[1, 2]])
            finally:
                check_tidy.REPO, check_tidy._STAGED = saved


class SharedPass(unittest.TestCase):
    """One clang-tidy run per file and flags that the clang-tidy, shape and includes gates all read: cached under the
    staged tree's id, so the second gate to need it reads the first's."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.cache = Path(self.tmp.name) / "cache"
        self.calls = []

    def tearDown(self):
        self.tmp.cleanup()

    def run_tidy(self, command, **kwargs):
        self.calls.append(command)
        fixes = next(
            a for a in command if a.startswith("--export-fixes=")
        ).removeprefix("--export-fixes=")
        Path(fixes).write_text("Diagnostics: []\n")
        return subprocess.CompletedProcess(
            command, 0, "/r/src/a.cpp:3:1: warning: w [bugprone-x]\n", ""
        )

    def shared(self, flags=("-DX",), tree="t1", full=True):
        return ts.shared_pass(
            Path("/r"),
            "src/a.cpp",
            "/b",
            list(flags),
            "c++",
            ("<.*>",),
            "/bin/clang-tidy",
            full=full,
            tree=tree,
            cache=self.cache,
            run=self.run_tidy,
        )

    def test_the_command_takes_every_gates_checks_over_the_directory_config(self):
        self.shared()
        command = self.calls[0]
        config = json.loads(
            next(a for a in command if a.startswith("--config=")).removeprefix(
                "--config="
            )
        )
        self.assertIs(config["InheritParentConfig"], True)
        self.assertEqual(
            config["Checks"], ",".join([*ts.SHAPE_CHECKS, "misc-include-cleaner"])
        )
        self.assertEqual(
            config["CheckOptions"], {"misc-include-cleaner.IgnoreHeaders": "<.*>"}
        )
        self.assertEqual(command[-2:], ["--", "-DX"])

    def test_outside_the_tidy_gates_scope_only_the_include_check_runs(self):
        self.shared(full=False)
        command = self.calls[0]
        self.assertIn("--checks=-*,misc-include-cleaner", command)
        config = json.loads(
            next(a for a in command if a.startswith("--config=")).removeprefix(
                "--config="
            )
        )
        self.assertNotIn("InheritParentConfig", config)

    def test_a_second_gate_reads_the_first_ones_run(self):
        first = self.shared()
        second = self.shared()
        self.assertEqual(len(self.calls), 1)
        self.assertEqual(first, second)
        self.assertIn("[bugprone-x]", second.output)
        self.assertEqual(second.fixes, "Diagnostics: []\n")

    def test_other_flags_or_another_staged_tree_run_again(self):
        self.shared()
        self.shared(flags=("-DY",))
        self.shared(tree="t2")
        self.assertEqual(len(self.calls), 3)

    def test_without_a_staged_tree_nothing_is_cached(self):
        self.shared(tree=None)
        self.shared(tree=None)
        self.assertEqual(len(self.calls), 2)
        self.assertFalse(self.cache.exists())

    def test_the_general_lint_drops_shape_and_include_findings_and_unstaged_lines(self):
        found = [
            ts.Finding("src/a.cpp", 3, "bugprone-x", "m"),
            ts.Finding("src/a.cpp", 9, "bugprone-x", "m"),
            ts.Finding(
                "src/a.cpp",
                3,
                "cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays",
                "m",
            ),
            ts.Finding("src/a.cpp", 3, "misc-include-cleaner", "m"),
        ]
        self.assertEqual(ts.general_findings(found, [[1, 4]]), [found[0]])
        self.assertEqual(ts.general_findings(found, None), found[:2])


if __name__ == "__main__":
    unittest.main()


class CompileArgs(unittest.TestCase):
    def test_drops_compiler_input_output_and_refused_flags(self):
        entry = {
            "directory": "/b",
            "file": "/r/src/a.cpp",
            "command": "/usr/bin/clang -DX=1 -I/r/src -mthumb-interwork -o a.o -c /r/src/a.cpp",
        }
        self.assertEqual(ts.compile_args(entry), ["-DX=1", "-I/r/src"])

    def test_reads_the_arguments_form(self):
        entry = {
            "directory": "/b",
            "file": "/r/src/a.cpp",
            "arguments": ["clang++", "-MF", "a.d", "-std=c++26", "/r/src/a.cpp"],
        }
        self.assertEqual(ts.compile_args(entry), ["-std=c++26"])
