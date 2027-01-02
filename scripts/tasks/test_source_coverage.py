#! /usr/bin/env python3
"""Unit tests for source_coverage.py and its profiles: every profile's shape and scope, the stretcher profile's harness
seams, and the report's missing-file error.

Run directly with:
    python3 scripts/tasks/test_source_coverage.py
"""

import os
import re
import sys
import tempfile
import types
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import scenario_gate
import source_coverage
from coverage_profiles import stretcher as sc


def _gate_module(run):
    return types.SimpleNamespace(Gate=type("Gate", (), {"run": run}))


def _task_test_module(environment):
    module = types.SimpleNamespace()
    if environment is not None:
        module._environment = environment
    return module


def _run(self, scenario=None, env=None, timeout=None):
    pass


def _environment(root, h, products):
    pass


# The rewrite's files the coverage list measures: the stretcher, the time-stretch and sample-read components, the head
# search the stretcher shares with the pitch shifter, the port and the read lease whole; the app's functions that drive
# them by prefix.
WHOLE = {
    "src/dsp/fixed/head_search/waveform_search.cppm",
    "src/dsp/fixed/timestretch/stretcher.cppm",
    "src/dsp/fixed/timestretch/stretcher.cpp",
    "src/dsp/fixed/timestretch/hop_clock.cppm",
    "src/dsp/fixed/timestretch/position.cppm",
    "src/dsp/fixed/timestretch/mix.cppm",
    "src/dsp/fixed/timestretch/context.cppm",
    "src/dsp/fixed/timestretch/leases.cppm",
    "src/dsp/fixed/timestretch/ratio.cppm",
    "src/dsp/fixed/timestretch/perc_fill.cppm",
    "src/deluge/model/voice/voice_sample_stretch_port.cpp",
    "src/deluge/model/sample/sample_read_lease.cpp",
    "src/dsp/fixed/sample_read/stage.cpp",
}
BY_PREFIX = {
    "src/deluge/model/clip/audio_clip.cpp",
    "src/deluge/model/sample/sample.cpp",
    "src/deluge/model/voice/voice_sample.cpp",
    "src/deluge/processing/engines/audio_engine.cpp",
    "src/instruments/classic/audio/sources/sample.cpp",
}


class ScopeTest(unittest.TestCase):
    def test_the_scope_is_the_rewrite_s_files(self):
        root = Path(__file__).resolve().parents[2]
        components = {
            str(path.relative_to(root))
            for directory in ("src/dsp/fixed/timestretch", "src/dsp/fixed/sample_read")
            for path in (root / directory).glob("*.cppm")
        }
        whole = {key for key, prefixes in sc.SCOPE.items() if prefixes is None}
        self.assertEqual(whole, WHOLE | components)
        self.assertEqual(
            {key for key, prefixes in sc.SCOPE.items() if prefixes is not None},
            BY_PREFIX,
        )
        self.assertIn(
            "deluge::instruments::classic::audio::sources::detail::PitchUndo::ratio(",
            sc.SCOPE["src/instruments/classic/audio/sources/sample.cpp"],
        )
        for key in sc.SCOPE:
            with self.subTest(key=key):
                self.assertTrue((root / key).is_file())


class ProfilesTest(unittest.TestCase):
    def test_every_profile_has_a_scope_its_pools_and_a_run(self):
        for name in source_coverage.profiles():
            profile = source_coverage.load_profile(name)
            with self.subTest(profile=name):
                self.assertTrue(profile.SCOPE)
                self.assertTrue(profile.POOLS)
                self.assertTrue(callable(profile.run))

    def test_every_scope_names_files_that_exist_and_functions_they_define(self):
        # A prefix whose function went is matched by nothing, and the report drops it without a word.
        root = Path(__file__).resolve().parents[2]
        for name in source_coverage.profiles():
            for key, prefixes in source_coverage.load_profile(name).SCOPE.items():
                with self.subTest(profile=name, key=key):
                    self.assertTrue((root / key).is_file())
                source = (root / key).read_text()
                for prefix in prefixes or ():
                    function = prefix.rsplit("::", 1)[-1].removesuffix("(")
                    with self.subTest(profile=name, key=key, prefix=prefix):
                        self.assertRegex(
                            source, rf"(?m)^\S[^;\n]*\b{re.escape(function)}\([^;]*$"
                        )

    def test_an_unknown_profile_fails_naming_the_known_ones(self):
        with self.assertRaisesRegex(ValueError, r"stretcher"):
            source_coverage.load_profile("no_such_profile")

    def test_the_instrument_clip_port_profile_plays_the_scene_specs_alone(self):
        from coverage_profiles import instrument_clip_port as icp

        self.assertEqual(("scenes",), icp.POOLS)
        self.assertTrue(callable(icp._run_spec))


class SeamsTest(unittest.TestCase):
    def test_the_harness_as_it_is_passes(self):
        sc.check_seams(scenario_gate, sc.load_task_test())

    def test_a_gate_run_with_another_signature_fails_naming_it(self):
        def run(self, scenario=None, env=None):
            pass

        with self.assertRaisesRegex(RuntimeError, r"scenario_gate\.Gate\.run"):
            sc.check_seams(_gate_module(run), _task_test_module(_environment))

    def test_a_missing_gate_run_fails_naming_it(self):
        with self.assertRaisesRegex(RuntimeError, r"scenario_gate\.Gate\.run"):
            sc.check_seams(
                types.SimpleNamespace(Gate=type("Gate", (), {})),
                _task_test_module(_environment),
            )

    def test_a_missing_environment_fails_naming_it(self):
        with self.assertRaisesRegex(RuntimeError, r"task-test\.py's _environment"):
            sc.check_seams(_gate_module(_run), _task_test_module(None))

    def test_an_environment_with_another_signature_fails_naming_it(self):
        def environment(root, h):
            pass

        with self.assertRaisesRegex(RuntimeError, r"task-test\.py's _environment"):
            sc.check_seams(_gate_module(_run), _task_test_module(environment))


class ShownTest(unittest.TestCase):
    def test_a_file_llvm_cov_did_not_write_fails_naming_it(self):
        with tempfile.TemporaryDirectory() as show:
            counts = source_coverage._shown(Path(show))
            with self.assertRaisesRegex(FileNotFoundError, r"src/deluge/a\.cpp"):
                counts("src/deluge/a.cpp")


class FunctionNameTest(unittest.TestCase):
    def test_a_static_function_s_name_loses_its_source_file(self):
        for name in (
            "sample.cpp:deluge::dsp::(anonymous namespace)::increment_of(unsigned int)",
            "pitch.cppm:deluge::dsp::(anonymous namespace)::increment_of(unsigned int)",
            "ff.c:deluge::dsp::(anonymous namespace)::increment_of(unsigned int)",
            "unity_0_cxx.cxx:deluge::dsp::(anonymous namespace)::increment_of(unsigned int)",
        ):
            self.assertEqual(
                source_coverage._without_file(name),
                "deluge::dsp::(anonymous namespace)::increment_of(unsigned int)",
            )

    def test_a_name_with_no_file_is_kept(self):
        for name in (
            "deluge::dsp::Stretcher::render(int)",
            "void deluge::f<a.cpp:x>(int)",
        ):
            self.assertEqual(source_coverage._without_file(name), name)


class RepoPathTest(unittest.TestCase):
    def test_a_relative_name_is_read_from_the_coverage_tree_not_the_working_directory(
        self,
    ):
        # The compile cache's relative-path launcher leaves the coverage mapping's names relative to the tree.
        tree = source_coverage.ROOT / source_coverage.COVERAGE_TREE
        name = f"{'../' * len(source_coverage.COVERAGE_TREE.parts)}src/dsp/fixed/timestretch/stretcher.cpp"
        with tempfile.TemporaryDirectory() as elsewhere:
            cwd = Path.cwd()
            try:
                os.chdir(elsewhere)
                self.assertEqual(
                    source_coverage._repo_path(name),
                    "src/dsp/fixed/timestretch/stretcher.cpp",
                )
            finally:
                os.chdir(cwd)
        self.assertEqual(
            source_coverage._repo_path(str(tree / name)),
            "src/dsp/fixed/timestretch/stretcher.cpp",
        )

    def test_a_name_outside_the_repository_is_refused(self):
        with self.assertRaises(ValueError):
            source_coverage._repo_path("/usr/include/c++/16/vector")


if __name__ == "__main__":
    unittest.main()
