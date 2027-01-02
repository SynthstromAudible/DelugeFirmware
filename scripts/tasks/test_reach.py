"""Unit tests for reach.py: what a gate's coverage reaches, and tests/reach.toml."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import reach

ROOT = Path("/r")
TREE = ROOT / "build" / "coverage" / "host-app"

EXPORT = {
    "data": [
        {
            "files": [
                {
                    "filename": "/r/src/ui/menus/a.cpp",
                    "summary": {"lines": {"covered": 3}},
                },
                {
                    "filename": "/r/src/ui/menus/b.cpp",
                    "summary": {"lines": {"covered": 0}},
                },
                {
                    "filename": "/r/build/host-app/gen.cpp",
                    "summary": {"lines": {"covered": 9}},
                },
                {
                    "filename": "/usr/include/c++/v1/vector",
                    "summary": {"lines": {"covered": 2}},
                },
                {"filename": "/r/src/dsp/x.h", "summary": {"lines": {"covered": 1}}},
            ]
        }
    ]
}

DEPS = """ui/CMakeFiles/ui.dir/menus/a.cpp.o: #deps 3, deps mtime 1 (VALID)
    /r/src/ui/menus/a.cpp
    /r/include/libdeluge/menu.h
    /usr/include/c++/v1/vector

ui/CMakeFiles/ui.dir/menus/b.cpp.o: #deps 2, deps mtime 1 (VALID)
    /r/src/ui/menus/b.cpp
    /r/src/model/song.h

music/CMakeFiles/music.dir/core.cppm.o: #deps 2, deps mtime 1 (VALID)
    /r/src/music/core.cppm
    /r/src/music/tables.h

music/CMakeFiles/music.dir/core/pitch.cppm.o: #deps 1, deps mtime 1 (VALID)
    /r/src/music/core/pitch.cppm

music/CMakeFiles/music@synth_0.dir/e25.bmi: #deps 1, deps mtime 1 (VALID)
    /r/src/music/core/pitch.cppm
"""

DDIS = [
    {
        "rules": [
            {
                "primary-output": "ui/CMakeFiles/ui.dir/menus/a.cpp.o",
                "requires": [
                    {"logical-name": "std"},
                    {"logical-name": "deluge.music.core"},
                ],
            }
        ]
    },
    {
        "rules": [
            {
                "primary-output": "music/CMakeFiles/music.dir/core.cppm.o",
                "provides": [
                    {
                        "logical-name": "deluge.music.core",
                        "source-path": "/r/src/music/core.cppm",
                    }
                ],
                "requires": [{"logical-name": "deluge.music.core:pitch"}],
            }
        ]
    },
    {
        "rules": [
            {
                "primary-output": "music/CMakeFiles/music.dir/core/pitch.cppm.o",
                "provides": [
                    {
                        "logical-name": "deluge.music.core:pitch",
                        "source-path": "/r/src/music/core/pitch.cppm",
                    }
                ],
            }
        ]
    },
]


class ExecutedTest(unittest.TestCase):
    def test_the_repository_files_with_a_covered_line(self):
        self.assertEqual(
            reach.executed_files(EXPORT, ROOT, TREE),
            {"src/ui/menus/a.cpp", "src/dsp/x.h"},
        )

    def test_a_relative_file_name_is_read_from_the_build_tree(self):
        # The cross-worktree compile cache builds with paths relative to the tree, and llvm-cov reports them so.
        export = {
            "data": [
                {
                    "files": [
                        {
                            "filename": "../../../src/ui/menus/a.cpp",
                            "summary": {"lines": {"covered": 3}},
                        },
                        {
                            "filename": "../../../build/gen/b.cpp",
                            "summary": {"lines": {"covered": 1}},
                        },
                    ]
                }
            ]
        }
        self.assertEqual(
            reach.executed_files(export, ROOT, TREE), {"src/ui/menus/a.cpp"}
        )


class ObjectsTest(unittest.TestCase):
    def setUp(self):
        self.objects = reach.Objects.parse(DEPS, DDIS, ROOT, TREE)

    def test_an_object_s_source_is_its_one_source_file(self):
        self.assertEqual(
            self.objects.sources["ui/CMakeFiles/ui.dir/menus/a.cpp.o"],
            "src/ui/menus/a.cpp",
        )
        self.assertNotIn(
            "music/CMakeFiles/music@synth_0.dir/e25.bmi", self.objects.sources
        )

    def test_a_unit_reaches_its_headers_and_the_modules_it_imports_transitively(self):
        self.assertEqual(
            self.objects.unit_reach("ui/CMakeFiles/ui.dir/menus/a.cpp.o"),
            {
                "src/ui/menus/a.cpp",
                "include/libdeluge/menu.h",
                "src/music/core.cppm",
                "src/music/tables.h",
                "src/music/core/pitch.cppm",
            },
        )

    def test_a_module_compiled_again_for_other_flags_still_reaches_its_files(self):
        # CMake compiles a module once more, to a BMI alone, for importers with other flags. That BMI provides the
        # module too but has no object, so no dependencies: the module's own object must stay its provider.
        again = {
            "rules": [
                {
                    "primary-output": "music/CMakeFiles/music@synth_0.dir/e25.bmi",
                    "provides": [
                        {
                            "logical-name": "deluge.music.core:pitch",
                            "source-path": "/r/src/music/core/pitch.cppm",
                        }
                    ],
                }
            ]
        }
        for ddis in (DDIS + [again], [again] + DDIS):
            objects = reach.Objects.parse(DEPS, ddis, ROOT, TREE)
            self.assertIn(
                "src/music/core/pitch.cppm",
                objects.unit_reach("ui/CMakeFiles/ui.dir/menus/a.cpp.o"),
            )

    def test_relative_dependencies_are_read_from_the_build_tree(self):
        deps = """app/CMakeFiles/app.dir/a.cpp.o: #deps 2, deps mtime 1 (VALID)
    ../../../src/ui/menus/a.cpp
    ../../../include/libdeluge/menu.h
"""
        objects = reach.Objects.parse(deps, [], ROOT, TREE)
        self.assertEqual(
            objects.sources["app/CMakeFiles/app.dir/a.cpp.o"], "src/ui/menus/a.cpp"
        )
        self.assertEqual(
            objects.deps["app/CMakeFiles/app.dir/a.cpp.o"],
            ["src/ui/menus/a.cpp", "include/libdeluge/menu.h"],
        )

    def test_a_gate_reaches_its_executed_units_and_files_only(self):
        executed = {"src/ui/menus/a.cpp", "src/dsp/x.h"}
        got = self.objects.gate_reach(executed)
        self.assertIn("src/dsp/x.h", got)
        self.assertIn("src/music/core/pitch.cppm", got)
        self.assertNotIn("src/model/song.h", got)

    def test_an_object_built_from_two_repository_sources_is_refused(self):
        # A unity batch compiles several .cpp files as one object: its coverage can't say which of them a gate's run
        # needs, so the record would credit every one with the first's gates.
        deps = """ui/CMakeFiles/ui.dir/Unity/unity_0_cxx.cxx.o: #deps 4, deps mtime 1 (VALID)
    /r/build/coverage/host-app/ui/CMakeFiles/ui.dir/Unity/unity_0_cxx.cxx
    /r/src/ui/menus/a.cpp
    /r/include/libdeluge/menu.h
    /r/src/ui/menus/b.cpp
"""
        with self.assertRaisesRegex(ValueError, r"unity_0_cxx\.cxx\.o.*a\.cpp.*b\.cpp"):
            reach.Objects.parse(deps, [], ROOT, TREE)

    def test_a_source_that_includes_a_header_or_an_inc_is_one_source(self):
        deps = """app/CMakeFiles/app.dir/a.cpp.o: #deps 3, deps mtime 1 (VALID)
    /r/src/ui/menus/a.cpp
    /r/src/ui/menus/a.h
    /r/src/ui/menus/table.inc
"""
        objects = reach.Objects.parse(deps, [], ROOT, TREE)
        self.assertEqual(
            objects.sources["app/CMakeFiles/app.dir/a.cpp.o"], "src/ui/menus/a.cpp"
        )

    def test_a_header_before_the_source_never_stands_as_the_source(self):
        # A forced include (-include) comes before the source in the object's dependencies.
        deps = """app/CMakeFiles/app.dir/a.cpp.o: #deps 3, deps mtime 1 (VALID)
    /r/src/prelude.h
    /r/src/ui/menus/a.cpp
    /r/src/ui/menus/a.h

app/CMakeFiles/app.dir/h.o: #deps 1, deps mtime 1 (VALID)
    /r/src/ui/menus/a.h
"""
        objects = reach.Objects.parse(deps, [], ROOT, TREE)
        self.assertEqual(
            objects.sources["app/CMakeFiles/app.dir/a.cpp.o"], "src/ui/menus/a.cpp"
        )
        self.assertNotIn("app/CMakeFiles/app.dir/h.o", objects.sources)
        self.assertEqual(
            objects.deps["app/CMakeFiles/app.dir/h.o"], ["src/ui/menus/a.h"]
        )

    def test_a_source_named_twice_is_still_one_source(self):
        deps = """app/CMakeFiles/app.dir/a.cpp.o: #deps 3, deps mtime 1 (VALID)
    /r/src/ui/menus/a.cpp
    /r/src/ui/menus/a.h
    ../../../src/ui/menus/a.cpp
"""
        objects = reach.Objects.parse(deps, [], ROOT, TREE)
        self.assertEqual(
            objects.sources["app/CMakeFiles/app.dir/a.cpp.o"], "src/ui/menus/a.cpp"
        )

    def test_a_c_object_s_source_is_its_c_file(self):
        deps = """fat/CMakeFiles/fat.dir/ff.c.o: #deps 2, deps mtime 1 (VALID)
    /r/src/storage/fat/ff.c
    /r/src/storage/fat/ff.h
"""
        objects = reach.Objects.parse(deps, [], ROOT, TREE)
        self.assertEqual(
            objects.sources["fat/CMakeFiles/fat.dir/ff.c.o"], "src/storage/fat/ff.c"
        )

    def test_an_implementation_unit_s_compiled_modules_are_not_sources(self):
        # The module interfaces it imports come in as BMIs from the build tree, beside its own .cpp.
        deps = """music/CMakeFiles/music.dir/core/pitch.cpp.o: #deps 4, deps mtime 1 (VALID)
    /r/build/coverage/host-app/music/CMakeFiles/music.dir/deluge.music.core.pcm
    /r/build/coverage/host-app/std_module/std.pcm
    /r/src/music/core/pitch.cpp
    /r/src/music/tables.h
"""
        objects = reach.Objects.parse(deps, [], ROOT, TREE)
        self.assertEqual(
            objects.sources["music/CMakeFiles/music.dir/core/pitch.cpp.o"],
            "src/music/core/pitch.cpp",
        )


class CppTest(unittest.TestCase):
    def test_the_repository_holds_no_c_or_cpp_file_under_another_suffix(self):
        tracked = subprocess.run(
            ["git", "ls-files", "src", "include", "tests"],
            cwd=Path(__file__).resolve().parents[2],
            capture_output=True,
            text=True,
            check=True,
        ).stdout.split()
        others = {".cxx", ".c++", ".hxx", ".hh", ".h++", ".inl", ".ipp", ".tpp", ".ixx"}
        self.assertEqual([p for p in tracked if Path(p).suffix in others], [])

    def test_a_path_through_the_build_tree_is_normalised_first(self):
        self.assertEqual(reach._in_repo("/r/build/../src/x.h", ROOT, TREE), "src/x.h")
        self.assertIsNone(reach._in_repo("/r/build/gen/x.h", ROOT, TREE))

    def test_a_relative_path_is_read_from_the_build_tree(self):
        self.assertEqual(reach._in_repo("../../../src/x.h", ROOT, TREE), "src/x.h")
        self.assertIsNone(reach._in_repo("gen/x.h", ROOT, TREE))
        self.assertIsNone(reach._in_repo("../../../../elsewhere/x.h", ROOT, TREE))

    def test_only_c_and_cpp_files_count(self):
        self.assertTrue(reach.is_cpp("src/a/b.cppm"))
        self.assertTrue(reach.is_cpp("src/a/b.inc"))
        self.assertFalse(reach.is_cpp("src/a/lib.rs"))


class Stand:
    def __init__(self, name, builds=("golden-vt-render",), tier="pr", variant_of=""):
        self.name, self.builds, self.tier, self.variant_of = (
            name,
            list(builds),
            tier,
            variant_of,
        )


class RecordableTest(unittest.TestCase):
    def test_the_render_scenario_gates_up_to_nightly_and_not_their_copies(self):
        entries = [
            Stand("a"),
            Stand("b", tier="nightly"),
            Stand("c", tier="manual"),
            Stand("d", builds=("host-app",)),
            Stand("app-asan-a", builds=("golden-vt-render-asan",), variant_of="a"),
        ]
        self.assertEqual([h.name for h in reach.recordable(entries)], ["a", "b"])


class ProblemsTest(unittest.TestCase):
    def test_a_record_for_a_gate_that_is_gone_or_not_recordable(self):
        record = reach.Reach.of(
            "abc", {"a": {"x.cpp"}, "gone": {"x.cpp"}, "d": {"x.cpp"}}
        )
        entries = [Stand("a"), Stand("d", builds=("host-app",)), Stand("e")]
        self.assertEqual(
            reach.problems(record, entries),
            [
                "tests/reach.toml: 'd' does not run golden_vt_render up to the nightly tier",
                "tests/reach.toml: 'gone' is no registry entry",
            ],
        )
        self.assertEqual(reach.unrecorded(record, entries), ["e"])


class RecordTest(unittest.TestCase):
    def test_a_gate_reaches_the_files_recorded_for_it(self):
        r = reach.Reach.of(
            "abc", {"a": {"x.cpp", "y.h", "a.cpp"}, "b": {"x.cpp", "y.h"}}
        )
        self.assertEqual(
            (r.gates, r.files("a"), r.files("b")),
            (["a", "b"], {"x.cpp", "y.h", "a.cpp"}, {"x.cpp", "y.h"}),
        )

    def test_a_partial_record_replaces_only_its_gates_and_drops_the_failed(self):
        old = reach.Reach.of(
            "abc", {"a": {"x.cpp", "a.cpp"}, "b": {"x.cpp", "b.cpp"}, "c": {"x.cpp"}}
        )
        r = old.updated("def", {"a": {"x.cpp", "a2.cpp"}}, dropped={"c"})
        self.assertEqual((r.commit, r.gates), ("def", ["a", "b"]))
        self.assertEqual(
            (r.files("a"), r.files("b")), ({"x.cpp", "a2.cpp"}, {"x.cpp", "b.cpp"})
        )

    def test_the_record_round_trips(self):
        r = reach.Reach.of(
            "abc",
            {
                "z": {"src/a.cpp", "src/c.h"},
                "m": {"src/a.cpp", "src/m.h"},
                "n": {"src/a.cpp", "src/c.h"},
            },
        )
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "tests").mkdir()
            (Path(d) / "tests" / "reach.toml").write_text(reach.dumps(r))
            self.assertEqual(reach.load(Path(d)), r)

    def test_no_record_is_none(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertIsNone(reach.load(Path(d)))

    def test_each_file_is_one_line_naming_its_gates_or_the_shorter_complement(self):
        r = reach.Reach.of(
            "abc",
            {"m": {"a.cpp", "b.cpp", "c.cpp"}, "n": {"a.cpp", "b.cpp"}, "z": {"a.cpp"}},
        )
        text = reach.dumps(r)
        self.assertIn("--record-reach", text.splitlines()[0])
        self.assertIn('"a.cpp" = "all"', text)
        self.assertIn('"b.cpp" = { except = ["z"] }', text)
        self.assertIn('"c.cpp" = ["m"]', text)
        self.assertLess(text.index('"a.cpp"'), text.index('"c.cpp"'))


if __name__ == "__main__":
    unittest.main()
