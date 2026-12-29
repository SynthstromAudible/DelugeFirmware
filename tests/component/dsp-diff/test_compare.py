# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for compare.py: dsp-diff's comparison of the outputs the host and ARM test trees' ctests write.

Gate dsp-diff-selftest:
    dsp-diff's comparison reports an output that differs, or that one tree lacks, and passes matching outputs; each
    tree's dsp_diff ctests run holding its build lock shared
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from unittest import mock

import compare


class Compare(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        root = Path(self._tmp.name)
        self.host, self.arm = root / "host", root / "arm"
        for tree in (self.host, self.arm):
            (tree / "dsp-diff").mkdir(parents=True)

    def tearDown(self):
        self._tmp.cleanup()

    def write(self, tree: Path, name: str, text: str) -> None:
        (tree / "dsp-diff" / name).write_text(text)

    def test_identical_outputs_match(self):
        for tree in (self.host, self.arm):
            self.write(tree, "dsp_diff-O0.txt", "1 2\n3 4\n")
        self.assertEqual(compare.differences(self.host, self.arm), [])

    def test_the_first_differing_line_is_reported(self):
        self.write(self.host, "dsp_diff-O2.txt", "1 2\n3 4\n5 6\n")
        self.write(self.arm, "dsp_diff-O2.txt", "1 2\n3 5\n5 7\n")
        self.assertEqual(
            compare.differences(self.host, self.arm),
            [compare.Difference("dsp_diff-O2.txt", 2, "3 4", "3 5")],
        )

    def test_an_output_one_tree_lacks_is_a_difference(self):
        self.write(self.host, "dsp_diff-O0.txt", "1\n")
        self.assertEqual(
            compare.differences(self.host, self.arm),
            [compare.Difference("dsp_diff-O0.txt", 0, "1", compare.MISSING)],
        )

    def test_an_output_that_stops_early_differs_where_it_stops(self):
        self.write(self.host, "dsp_diff-O0.txt", "1\n2\n")
        self.write(self.arm, "dsp_diff-O0.txt", "1\n")
        self.assertEqual(
            compare.differences(self.host, self.arm),
            [compare.Difference("dsp_diff-O0.txt", 2, "2", compare.END)],
        )

    def test_an_empty_output_one_tree_lacks_shows_as_ended(self):
        self.write(self.arm, "dsp_diff-O0.txt", "")
        self.assertEqual(
            compare.differences(self.host, self.arm),
            [compare.Difference("dsp_diff-O0.txt", 0, compare.MISSING, compare.END)],
        )

    def test_no_outputs_at_all_fails(self):
        self.assertNotEqual(compare.main([str(self.host), str(self.arm)]), 0)

    def test_matching_outputs_pass(self):
        for tree in (self.host, self.arm):
            self.write(tree, "dsp_diff-O0.txt", "7\n")
        self.assertEqual(compare.main([str(self.host), str(self.arm)]), 0)


class RunCtests(unittest.TestCase):
    def test_a_tree_s_ctests_run_holding_its_build_lock_shared(self):
        tree = Path(self.enterContext(tempfile.TemporaryDirectory()))
        with (
            mock.patch.object(
                compare.tb.shutil, "which", return_value="/usr/bin/flock"
            ),
            mock.patch.object(
                compare.subprocess, "run", return_value=mock.Mock(returncode=0)
            ) as run,
        ):
            self.assertEqual(compare.run_ctests(tree, ["-C", "Debug"]), 0)
        self.assertEqual(
            run.call_args.args[0][:5],
            ["flock", "-s", "-o", str(tree / ".build.lock"), "ctest"],
        )


if __name__ == "__main__":
    unittest.main()
