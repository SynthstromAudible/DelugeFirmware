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
            self.assertEqual(
                (out / "std.compat.cppm").read_text(), "export module std.compat;\n"
            )

    def test_an_unchanged_source_is_not_rewritten(self):
        with tempfile.TemporaryDirectory() as d:
            manifest = self.make(Path(d), STD15)
            out = Path(d) / "out"
            sms.main([str(manifest), str(out)])
            before = (out / "std.cppm").stat().st_mtime_ns
            sms.main([str(manifest), str(out)])
            self.assertEqual((out / "std.cppm").stat().st_mtime_ns, before)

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
