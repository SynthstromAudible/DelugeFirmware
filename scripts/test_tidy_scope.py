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

import subprocess
import tempfile
import unittest
from pathlib import Path

import check_tidy
import tidy_scope as ts
from test_check_layers import TABLE, Repo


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

    def test_clang_tidy_env_wins(self):
        chosen = self.fake("env/clang-tidy", "LLVM version 1.0.0")
        compiler = self.fake("llvm/clang++", "clang version 23.1.5")
        self.assertEqual(ts.find_tidy({"CLANG_TIDY": chosen}, compiler, None), chosen)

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
        compiler = self.fake("llvm/clang++", f"clang version {ts.TIDY_MAJOR}.1.5")
        tidy = self.fake("llvm/clang-tidy", f"LLVM version {ts.TIDY_MAJOR}.1.5")
        self.assertIsNone(ts.version_problem(tidy, compiler))

    def test_a_tidy_at_another_version_than_the_compiler_is_refused(self):
        compiler = self.fake("llvm/clang++", f"clang version {ts.TIDY_MAJOR}.1.5")
        tidy = self.fake("other/clang-tidy", f"LLVM version {ts.TIDY_MAJOR}.1.4")
        self.assertIn("does not match the compiler", ts.version_problem(tidy, compiler))

    def test_a_tidy_of_another_major_is_refused(self):
        compiler = self.fake("llvm/clang++", "clang version 99.1.0")
        tidy = self.fake("llvm/clang-tidy", "LLVM version 99.1.0")
        self.assertIn(f"clang-tidy {ts.TIDY_MAJOR}", ts.version_problem(tidy, compiler))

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
            _, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(
            flags,
            ["-fmodule-file=std=thumb/std.pcm", "-fmodule-file=m=lib/Debug/m.pcm"],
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
            self.assertEqual(
                ts.built_modules(build, "Debug"), ["-fmodule-file=m=lib/Debug/m.pcm"]
            )

    def test_a_borrowed_entry_leaves_its_module_map_behind(self):
        db = [self.module_entry("/b/lib", "Debug", "m.cpp")]
        _, flags = ts.flags_for(db, self.config, "src/lib/a.h")
        self.assertEqual(flags, ["-DDebug"])


class ModuleBuild(unittest.TestCase):
    def setUp(self):
        ts._BUILT.clear()

    def entry(self, directory: str, file: str, output: str) -> dict:
        return {
            "directory": directory,
            "file": file,
            "arguments": ["cc", "-o", output, "-c", file],
        }

    def test_the_targets_that_own_module_interfaces(self):
        db = [
            self.entry(
                "/b",
                "/r/src/music/music.cppm",
                "src/music/CMakeFiles/deluge_music.dir/Debug/music.cppm.obj",
            ),
            self.entry(
                "/b",
                "/r/src/music/key.cppm",
                "src/music/CMakeFiles/deluge_music.dir/Release/key.cppm.obj",
            ),
            self.entry(
                "/b",
                "/r/src/music/key.cpp",
                "src/music/CMakeFiles/deluge_music.dir/Debug/key.cpp.obj",
            ),
            self.entry(
                "/t", "/r/src/s/v.cppm", "libs/s/CMakeFiles/deluge_s.dir/Debug/v.cppm.o"
            ),
        ]
        self.assertEqual(
            ts.module_targets(db), {"/b": ["deluge_music"], "/t": ["deluge_s"]}
        )

    def test_the_module_targets_are_built_for_each_tree_and_configuration_in_use(self):
        with tempfile.TemporaryDirectory() as build:
            (Path(build) / "CMakeCache.txt").write_text(
                "CMAKE_COMMAND:INTERNAL=/tools/cmake\n"
            )
            db = [
                self.entry(
                    build,
                    "/r/src/music/music.cppm",
                    "src/music/CMakeFiles/deluge_music.dir/Debug/music.cppm.obj",
                ),
                self.entry(
                    build,
                    "/r/src/lib/x.cpp",
                    "src/lib/CMakeFiles/lib.dir/Debug/x.cpp.obj",
                ),
                self.entry(
                    build,
                    "/r/src/lib/y.c",
                    "src/lib/CMakeFiles/lib.dir/Release/y.c.obj",
                ),
            ]
            calls = []

            def run(command, **kwargs):
                calls.append(command)
                return subprocess.CompletedProcess(command, 0, "", "")

            problem = ts.build_modules(db, [db[1], db[1]], run)
        self.assertIsNone(problem)
        self.assertEqual(
            calls,
            [
                [
                    "/tools/cmake",
                    "--build",
                    build,
                    "--config",
                    "Debug",
                    "--target",
                    "deluge_music",
                ]
            ],
        )

    def test_a_tree_without_modules_builds_nothing(self):
        db = [
            self.entry(
                "/b", "/r/src/lib/x.cpp", "src/lib/CMakeFiles/lib.dir/Debug/x.cpp.obj"
            )
        ]
        calls = []
        self.assertIsNone(
            ts.build_modules(db, db, lambda command, **kwargs: calls.append(command))
        )
        self.assertEqual(calls, [])

    def test_a_failed_build_says_so(self):
        db = [
            self.entry(
                "/b",
                "/r/src/music/music.cppm",
                "src/music/CMakeFiles/deluge_music.dir/Debug/music.cppm.obj",
            ),
            self.entry(
                "/b", "/r/src/lib/x.cpp", "src/lib/CMakeFiles/lib.dir/Debug/x.cpp.obj"
            ),
        ]

        def run(command, **kwargs):
            return subprocess.CompletedProcess(command, 1, "", "error: boom\n")

        problem = ts.build_modules(db, [db[1]], run)
        self.assertIn("deluge_music", problem)
        self.assertIn("error: boom", problem)

    def test_a_tree_and_configuration_is_built_once(self):
        db = [
            self.entry(
                "/b",
                "/r/src/music/music.cppm",
                "src/music/CMakeFiles/deluge_music.dir/Debug/music.cppm.obj",
            ),
            self.entry(
                "/b", "/r/src/lib/x.cpp", "src/lib/CMakeFiles/lib.dir/Debug/x.cpp.obj"
            ),
        ]
        calls = []

        def run(command, **kwargs):
            calls.append(command)
            return subprocess.CompletedProcess(command, 0, "", "")

        ts.build_modules(db, [db[1]], run)
        ts.build_modules(db, [db[1]], run)
        self.assertEqual(len(calls), 1)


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


if __name__ == "__main__":
    unittest.main()
