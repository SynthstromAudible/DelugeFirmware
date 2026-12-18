"""Tests for std_module_flags: std and std.compat built for a hand-written compile, and the flags that import them.

Gate std-module-selftest:
    the std module sources carry GCC 16's guards on libstdc++ 15 (test_std_module_source), the prelude imports std and
    empties later standard includes (test_std_prelude), the import gate finds and rewrites textual standard headers
    (test_check_std_imports), and a hand-written compile gets std built for its own compiler and flags (this file)
"""

from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import std_module_flags as smf


class Directory(unittest.TestCase):
    def test_each_compiler_and_flag_set_has_its_own(self):
        cache = Path("/c")
        one = smf.directory_for(cache, "clang++", ["-std=c++23"])
        self.assertEqual(one, smf.directory_for(cache, "clang++", ["-std=c++23"]))
        self.assertNotEqual(
            one, smf.directory_for(cache, "clang++", ["-std=c++23", "-m32"])
        )
        self.assertNotEqual(one, smf.directory_for(cache, "g++", ["-std=c++23"]))
        self.assertEqual(one.parent, cache)

    def test_the_flags_name_both_modules_and_the_prelude(self):
        flags = smf.uses(Path("/d"))
        self.assertIn("-fmodule-file=std=/d/std.pcm", flags)
        self.assertIn("-fmodule-file=std.compat=/d/std.compat.pcm", flags)
        self.assertIn("-include/d/prelude.h", flags)
        self.assertIn("-isystem/d/overlay", flags)


class MultilibManifest(unittest.TestCase):
    """A bare-metal clang searches only the sysroot's base multilib; the flags' libstdc++ configuration names theirs."""

    def sysroot(self, root: Path) -> Path:
        sysroot = root / "arm-none-eabi"
        lib = sysroot / "lib" / "thumb" / "v7-a+simd" / "hard"
        lib.mkdir(parents=True)
        (lib / "libstdc++.modules.json").write_text("{}")
        return sysroot

    def test_the_multilib_of_the_libstdcxx_include_is_found(self):
        with tempfile.TemporaryDirectory() as d:
            sysroot = self.sysroot(Path(d))
            include = sysroot / "include/c++/16.2.1/arm-none-eabi/thumb/v7-a+simd/hard"
            for flags in (
                [f"--sysroot={sysroot}", f"-isystem{include}"],
                [f"--sysroot={sysroot}", "-isystem", str(include)],
            ):
                self.assertEqual(
                    smf.multilib_manifest(flags),
                    sysroot / "lib/thumb/v7-a+simd/hard/libstdc++.modules.json",
                )

    def test_flags_without_a_sysroot_or_a_multilib_name_none(self):
        with tempfile.TemporaryDirectory() as d:
            sysroot = self.sysroot(Path(d))
            self.assertIsNone(smf.multilib_manifest([f"--sysroot={sysroot}"]))
            self.assertIsNone(
                smf.multilib_manifest(["-isystem/x/include/c++/16/arm-none-eabi/thumb"])
            )

    def test_a_multilib_without_a_manifest_names_none(self):
        with tempfile.TemporaryDirectory() as d:
            sysroot = self.sysroot(Path(d))
            include = sysroot / "include/c++/16.2.1/arm-none-eabi/arm/v5te/hard"
            self.assertIsNone(
                smf.multilib_manifest([f"--sysroot={sysroot}", f"-isystem{include}"])
            )


class Library(unittest.TestCase):
    """The flags choose the C++ library; libc++'s manifest, in a flat sysroot, names its own include directories."""

    def libcxx(self, root: Path) -> Path:
        sysroot = root / "llvm-runtimes"
        (sysroot / "lib").mkdir(parents=True)
        (sysroot / "share" / "libc++" / "v1").mkdir(parents=True)
        manifest = sysroot / "lib" / "libc++.modules.json"
        manifest.write_text(
            '{"modules": [{"logical-name": "std", "source-path": "../share/libc++/v1/std.cppm",'
            ' "local-arguments": {"system-include-directories": ["../share/libc++/v1"]}}]}'
        )
        return sysroot

    def test_libcxx_where_the_flags_say_so(self):
        self.assertEqual(smf.library_of(["-stdlib=libc++"]), "libc++")
        self.assertEqual(smf.library_of(["-stdlib=libstdc++"]), "libstdc++")
        self.assertEqual(smf.library_of([]), "libstdc++")

    def test_the_libcxx_manifest_is_the_sysroots(self):
        with tempfile.TemporaryDirectory() as d:
            sysroot = self.libcxx(Path(d))
            flags = ["-stdlib=libc++", f"--sysroot={sysroot}"]
            self.assertEqual(
                smf.manifest_for("cc", flags, "libc++"),
                sysroot / "lib" / "libc++.modules.json",
            )

    def test_the_manifests_include_directories_are_searched(self):
        with tempfile.TemporaryDirectory() as d:
            sysroot = self.libcxx(Path(d))
            manifest = sysroot / "lib" / "libc++.modules.json"
            self.assertEqual(
                smf.library_directories(manifest, "libc++"),
                [(sysroot / "share" / "libc++" / "v1").resolve()],
            )

    def test_libcxxs_headers_are_where_its_config_is(self):
        with tempfile.TemporaryDirectory() as d:
            deps = Path(d) / "std.d"
            deps.write_text(
                "std.o: std.cppm \\\n  /x/include/c++/v1/__config \\\n  /x/include/stdio.h\n"
            )
            self.assertEqual(
                smf.header_root(deps, Path(d) / "m.json", "libc++"),
                Path("/x/include/c++/v1"),
            )


class Reuse(unittest.TestCase):
    def test_a_built_directory_is_not_built_again(self):
        with tempfile.TemporaryDirectory() as work:
            cache = Path(work)
            directory = smf.directory_for(cache, "cc", [])
            directory.mkdir()
            (directory / "done").write_text("")
            with mock.patch.object(smf, "build") as build:
                self.assertEqual(smf.std_module(cache, "cc", []), smf.uses(directory))
            build.assert_not_called()

    def test_a_failed_build_is_built_again_next_time(self):
        with tempfile.TemporaryDirectory() as work:
            cache = Path(work)
            with (
                mock.patch.object(smf, "build", side_effect=RuntimeError("no")),
                self.assertRaises(RuntimeError),
            ):
                smf.std_module(cache, "cc", [])
            with mock.patch.object(smf, "build") as build:
                smf.std_module(cache, "cc", [])
            build.assert_called_once()


@unittest.skipUnless(shutil.which("clang++"), "needs clang++")
class HostCompile(unittest.TestCase):
    def test_a_program_imports_std_and_std_compat_with_the_flags(self):
        with tempfile.TemporaryDirectory() as work:
            work = Path(work)
            flags = ["-std=c++23"]
            use = smf.std_module(work / "cache", "clang++", flags)
            main = work / "main.cpp"
            main.write_text(
                "import std.compat;\n"
                "int main() { std::vector<int> v{1, 2}; return ::abs(v[0] - v[1]) == 1 && std::max(v[0], v[1]) == 2"
                " ? 0 : 1; }\n"
            )
            subprocess.run(
                ["clang++", *flags, *use, str(main), "-o", str(work / "main")],
                check=True,
            )
            self.assertEqual(
                subprocess.run([str(work / "main")], check=False).returncode, 0
            )


if __name__ == "__main__":
    unittest.main()
