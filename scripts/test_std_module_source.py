"""Tests for std_module_source: the std module sources copied from the toolchain, guarded where libstdc++ 15 isn't."""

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
        inc.mkdir(parents=True)
        (inc / "std.cc").write_text(std)
        (inc / "std.compat.cc").write_text("export module std.compat;\n")
        lib = root / "lib"
        lib.mkdir()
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
