"""Specs for scripts/oracle_reach.py: which files it measures, and the gap between two coverage runs."""

import importlib.util
import tempfile
import unittest
from pathlib import Path

_spec = importlib.util.spec_from_file_location(
    "oracle_reach", Path(__file__).parents[1] / "oracle_reach.py"
)
oracle_reach = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(oracle_reach)


def export(files):
    """An `llvm-cov export` document holding `files`: (name, segments, branches) each."""
    return {
        "data": [
            {
                "files": [
                    {"filename": n, "segments": s, "branches": b} for n, s, b in files
                ]
            }
        ]
    }


class Measured(unittest.TestCase):
    def test_takes_the_ui_and_the_surviving_adapters_only(self):
        self.assertTrue(
            oracle_reach.measured("src/ui/scenes/session/session_scene.cpp")
        )
        self.assertTrue(
            oracle_reach.measured(
                "/abs/checkout/src/deluge/gui/ui/shell_host/clip_rows.cpp"
            )
        )
        self.assertFalse(
            oracle_reach.measured("src/deluge/gui/ui/shell_host/root_views.cpp")
        )
        self.assertFalse(oracle_reach.measured("src/deluge/gui/views/session_root.cpp"))
        self.assertFalse(
            oracle_reach.measured("tests/integration/ui/scenes/session_scene_spec.cpp")
        )


class Covered(unittest.TestCase):
    def test_a_line_counts_when_a_counted_region_starts_on_it(self):
        # segments: [line, column, count, has_count, is_region_entry, is_gap_region]
        segs = [
            [1, 1, 3, True, True, False],
            [2, 1, 0, True, True, False],
            [3, 1, 5, True, True, True],
        ]
        self.assertEqual(
            oracle_reach.covered(export([("src/ui/x.cpp", segs, [])])),
            {"src/ui/x.cpp": ({1}, set())},
        )

    def test_a_branch_side_counts_when_it_was_taken(self):
        # branches: [line, column, end_line, end_column, true_count, false_count, file_id, expanded_file_id, kind]
        c = oracle_reach.covered(
            export([("src/ui/x.cpp", [], [[2, 5, 2, 9, 1, 0, 0, 0, 4]])])
        )
        self.assertEqual(c, {"src/ui/x.cpp": (set(), {(2, 5, True)})})


class Gap(unittest.TestCase):
    def test_is_what_a_covers_and_b_does_not(self):
        segs = [[1, 1, 3, True, True, False], [2, 1, 1, True, True, False]]
        a = oracle_reach.covered(
            export([("src/ui/x.cpp", segs, [[2, 5, 2, 9, 1, 1, 0, 0, 4]])])
        )
        b = oracle_reach.covered(
            export([("src/ui/x.cpp", segs, [[2, 5, 2, 9, 1, 0, 0, 0, 4]])])
        )
        self.assertEqual(
            oracle_reach.gap(a, b), {"src/ui/x.cpp": (set(), {(2, 5, False)})}
        )

    def test_is_empty_when_b_covers_everything_a_does(self):
        a = oracle_reach.covered(
            export([("src/ui/x.cpp", [[4, 1, 2, True, True, False]], [])])
        )
        self.assertEqual(oracle_reach.gap(a, a), {})

    def test_holds_all_of_a_file_b_never_reached(self):
        a = oracle_reach.covered(
            export([("src/ui/y.cpp", [[7, 1, 1, True, True, False]], [])])
        )
        self.assertEqual(oracle_reach.gap(a, {}), {"src/ui/y.cpp": ({7}, set())})


class Cards(unittest.TestCase):
    def test_reads_the_spec_cards_table(self):
        with tempfile.TemporaryDirectory() as d:
            t = Path(d) / "tests/integration/checks"
            t.mkdir(parents=True)
            (t / "scenes_spec_cards.txt").write_text(
                "# comment\nfoo_spec tests/fixtures/x\nbar_spec none\n"
            )
            self.assertEqual(
                oracle_reach.cards(Path(d)),
                {"foo_spec": "tests/fixtures/x", "bar_spec": "none"},
            )


if __name__ == "__main__":
    unittest.main()
