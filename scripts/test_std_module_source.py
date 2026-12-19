"""Tests for std_module_source: the std module sources copied from the toolchain, guarded where libstdc++ 15 isn't.

Gate std-module-selftest:
    the std module sources carry GCC 16's guards on libstdc++ 15 (this file), the prelude imports std and empties later
    standard includes (test_std_prelude), and the import gate finds and rewrites textual standard headers
    (test_check_std_imports)
"""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import std_module_source as sms

STD15 = """export namespace std
{
  using std::atomic_flag_test;
  using std::atomic_flag_wait;
  using std::atomic_init;
}
export namespace std
{
  using std::condition_variable;
  using std::cv_status;
}
export namespace std::pmr
{
  using std::pmr::synchronized_pool_resource;
  using std::pmr::unsynchronized_pool_resource;
}
"""


class Guard(unittest.TestCase):
    def test_each_thread_name_takes_gcc_16s_guard(self):
        out = sms.guard(STD15)
        self.assertIn(
            "#if __cpp_lib_atomic_wait\n  using std::atomic_flag_wait;\n#endif\n", out
        )
        self.assertIn(
            "#if _GLIBCXX_HAS_GTHREADS\n  using std::condition_variable;\n#endif\n", out
        )
        self.assertIn(
            "#if _GLIBCXX_HAS_GTHREADS\n  using std::pmr::synchronized_pool_resource;\n#endif\n",
            out,
        )

    def test_other_names_are_untouched(self):
        out = sms.guard(STD15)
        self.assertIn("{\n  using std::atomic_flag_test;\n", out)
        self.assertIn("#endif\n  using std::atomic_init;\n", out)
        self.assertIn("  using std::pmr::unsynchronized_pool_resource;\n", out)
        self.assertNotIn("#if __cpp_lib_atomic_wait\n  using std::atomic_init;", out)

    def test_a_source_that_already_guards_a_name_is_left_alone(self):
        guarded = "#if __cpp_lib_latch\n  using std::latch;\n#endif\n"
        self.assertEqual(sms.guard(guarded), guarded)


INDIRECT = """namespace std {
  namespace pmr
  {
    template<typename _Tp>
      using indirect = indirect<_Tp, polymorphic_allocator<_Tp>>;
  }
  namespace pmr
  {
    template<typename _Tp>
      using polymorphic = polymorphic<_Tp, polymorphic_allocator<_Tp>>;
  }
}
"""


FSTREAM = """#  include <__config>
#  if _LIBCPP_HAS_FILESYSTEM && _LIBCPP_HAS_LOCALIZATION || _LIBCPP_LIBC_NEWLIB
class basic_filebuf;
#  endif
"""


SETJMP = """typedef struct {
    int        savesigs;
    __sigset_t sigs;
    jmp_buf    jmpb;
} sigjmp_buf[1];
"""


class TagSigjmpBuf(unittest.TestCase):
    def test_the_struct_behind_the_array_typedef_gets_a_tag(self):
        self.assertEqual(
            sms.tag_sigjmp_buf(SETJMP),
            SETJMP.replace("typedef struct {", "typedef struct __sigjmp_buf {"),
        )

    def test_a_header_without_it_needs_no_copy(self):
        self.assertIsNone(sms.tag_sigjmp_buf("typedef int jmp_buf[10];\n"))


class GuardFstream(unittest.TestCase):
    def test_libcxx_fstream_needs_localization_even_on_newlib(self):
        self.assertEqual(
            sms.guard_fstream(FSTREAM),
            FSTREAM.replace(
                "_LIBCPP_HAS_FILESYSTEM && _LIBCPP_HAS_LOCALIZATION || _LIBCPP_LIBC_NEWLIB",
                "(_LIBCPP_HAS_FILESYSTEM || _LIBCPP_LIBC_NEWLIB) && _LIBCPP_HAS_LOCALIZATION",
            ),
        )

    def test_a_correctly_guarded_fstream_needs_no_copy(self):
        self.assertIsNone(sms.guard_fstream("#  if _LIBCPP_HAS_LOCALIZATION\n"))


class Quiet(unittest.TestCase):
    def test_warnings_are_off_from_the_global_module_fragment(self):
        text = "// licence\n\nmodule;\n#include <bits/stdc++.h>\nexport module std;\n"
        self.assertEqual(
            sms.quiet(text),
            "// licence\n\nmodule;\n"
            + sms.QUIET
            + "#include <bits/stdc++.h>\nexport module std;\n",
        )

    def test_warnings_are_off_from_the_module_declaration_without_a_fragment(self):
        self.assertEqual(
            sms.quiet("export module std.compat;\nexport import std;\n"),
            "export module std.compat;\n" + sms.QUIET + "export import std;\n",
        )

    def test_it_is_idempotent(self):
        once = sms.quiet("module;\nexport module std;\n")
        self.assertEqual(sms.quiet(once), once)


class Split(unittest.TestCase):
    def test_the_body_after_the_module_declaration_moves_to_a_system_header(self):
        unit, body = sms.split(
            "module;\n#include <x>\nexport module std;\nexport namespace std { using std::_Exit; }\n",
            "std",
        )
        self.assertEqual(
            unit, 'module;\n#include <x>\nexport module std;\n#include "std.body.h"\n'
        )
        self.assertEqual(
            body,
            "#pragma clang system_header\nexport namespace std { using std::_Exit; }\n",
        )

    def test_a_partition_or_dotted_name_keeps_its_own_body_name(self):
        unit, body = sms.split("export module std.compat;\nexport { }\n", "std.compat")
        self.assertEqual(
            unit, 'export module std.compat;\n#include "std.compat.body.h"\n'
        )
        self.assertTrue(body.startswith("#pragma clang system_header\n"))

    def test_a_source_without_a_module_declaration_is_left_whole(self):
        self.assertEqual(sms.split("int x;\n", "std"), ("int x;\n", None))


class QualifyAliases(unittest.TestCase):
    def test_the_pmr_aliases_name_the_std_templates(self):
        out = sms.qualify_aliases(INDIRECT)
        self.assertIn(
            "using indirect = std::indirect<_Tp, polymorphic_allocator<_Tp>>;", out
        )
        self.assertIn(
            "using polymorphic = std::polymorphic<_Tp, polymorphic_allocator<_Tp>>;",
            out,
        )

    def test_it_is_idempotent(self):
        once = sms.qualify_aliases(INDIRECT)
        self.assertEqual(sms.qualify_aliases(once), once)


class Write(unittest.TestCase):
    def make(self, root: Path, std: str) -> Path:
        inc = root / "include" / "bits"
        inc.mkdir(parents=True, exist_ok=True)
        (inc / "std.cc").write_text(std)
        (inc / "std.compat.cc").write_text("export module std.compat;\n")
        lib = root / "lib"
        lib.mkdir(exist_ok=True)
        manifest = lib / "libstdc++.modules.json"
        manifest.write_text(
            json.dumps(
                {
                    "version": 1,
                    "revision": 1,
                    "modules": [
                        {
                            "logical-name": "std",
                            "source-path": "../include/bits/std.cc",
                        },
                        {
                            "logical-name": "std.compat",
                            "source-path": "../include/bits/std.compat.cc",
                        },
                    ],
                }
            )
        )
        return manifest

    def test_both_sources_are_written_guarded(self):
        with tempfile.TemporaryDirectory() as d:
            manifest = self.make(Path(d), STD15)
            out = Path(d) / "out"
            self.assertEqual(sms.main([str(manifest), str(out)]), 0)
            self.assertIn("#if _GLIBCXX_HAS_GTHREADS", (out / "std.cppm").read_text())
            self.assertIn(sms.QUIET, (out / "std.cppm").read_text())
            self.assertEqual(
                (out / "std.compat.cppm").read_text(),
                "export module std.compat;\n"
                + sms.QUIET
                + '#include "std.compat.body.h"\n',
            )
            self.assertEqual(
                (out / "std.compat.body.h").read_text(), "#pragma clang system_header\n"
            )

    def test_an_unchanged_source_is_not_rewritten(self):
        with tempfile.TemporaryDirectory() as d:
            manifest = self.make(Path(d), STD15)
            out = Path(d) / "out"
            sms.main([str(manifest), str(out)])
            before = (out / "std.cppm").stat().st_mtime_ns
            sms.main([str(manifest), str(out)])
            self.assertEqual((out / "std.cppm").stat().st_mtime_ns, before)

    def test_the_overlay_holds_a_fixed_indirect_h_when_the_library_has_one(self):
        with tempfile.TemporaryDirectory() as d:
            manifest = self.make(Path(d), STD15)
            (Path(d) / "include" / "bits" / "indirect.h").write_text(INDIRECT)
            overlay = Path(d) / "overlay"
            self.assertEqual(
                sms.main(
                    [str(manifest), str(Path(d) / "out"), "--overlay", str(overlay)]
                ),
                0,
            )
            self.assertIn(
                "= std::indirect<", (overlay / "bits" / "indirect.h").read_text()
            )

    def test_the_overlay_is_emptied_when_the_library_has_none(self):
        with tempfile.TemporaryDirectory() as d:
            manifest = self.make(Path(d), STD15)
            overlay = Path(d) / "overlay"
            (overlay / "bits").mkdir(parents=True)
            (overlay / "bits" / "indirect.h").write_text("stale")
            self.assertEqual(
                sms.main(
                    [str(manifest), str(Path(d) / "out"), "--overlay", str(overlay)]
                ),
                0,
            )
            self.assertFalse((overlay / "bits" / "indirect.h").exists())
            self.assertTrue(overlay.is_dir())

    def fixes(self, d: Path, headers: dict[str, str]) -> Path:
        """Run with an overlay and a header listing of @p headers (name: text), some under the overlay already."""
        manifest = self.make(d, STD15)
        overlay = d / "overlay"
        overlay.mkdir(exist_ok=True)
        listed = []
        for name, text in headers.items():
            path = d / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
            listed.append(str(path))
        deps = d / "std.d"
        deps.write_text("std.o: std.cppm \\\n  " + " \\\n  ".join(listed) + "\n")
        args = [str(manifest), str(d / "out"), "--overlay", str(overlay)]
        self.assertEqual(sms.main([*args, "--deps", str(deps)]), 0)
        return overlay

    def test_the_overlay_holds_libcxx_fstream_guarded_on_localization(self):
        with tempfile.TemporaryDirectory() as d:
            overlay = self.fixes(Path(d), {"v1/fstream": FSTREAM})
            self.assertIn(
                "#  if (_LIBCPP_HAS_FILESYSTEM || _LIBCPP_LIBC_NEWLIB) && _LIBCPP_HAS_LOCALIZATION\n",
                (overlay / "fstream").read_text(),
            )
            self.fixes(Path(d), {"v1/fstream": "#  if _LIBCPP_HAS_LOCALIZATION\n"})
            self.assertFalse((overlay / "fstream").exists())

    def test_the_overlay_holds_setjmp_h_with_sigjmp_buf_tagged(self):
        with tempfile.TemporaryDirectory() as d:
            overlay = self.fixes(Path(d), {"include/setjmp.h": SETJMP})
            self.assertIn(
                "typedef struct __sigjmp_buf {", (overlay / "setjmp.h").read_text()
            )

    def test_the_overlays_own_copies_are_not_the_library(self):
        with tempfile.TemporaryDirectory() as d:
            overlay = self.fixes(Path(d), {"include/setjmp.h": SETJMP})
            fixed = (overlay / "setjmp.h").read_text()
            self.fixes(Path(d), {"overlay/setjmp.h": fixed, "include/setjmp.h": SETJMP})
            self.assertEqual((overlay / "setjmp.h").read_text(), fixed)

    def test_a_manifest_without_std_compat_fails(self):
        with tempfile.TemporaryDirectory() as d:
            manifest = Path(d) / "m.json"
            manifest.write_text(
                json.dumps(
                    {"modules": [{"logical-name": "std", "source-path": "x.cc"}]}
                )
            )
            self.assertEqual(sms.main([str(manifest), str(Path(d) / "out")]), 1)


if __name__ == "__main__":
    unittest.main()
