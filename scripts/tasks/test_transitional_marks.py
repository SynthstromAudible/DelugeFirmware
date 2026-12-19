#! /usr/bin/env python3
"""Unit tests for transitional_marks.py: every listed transitional part names the phase that removes it, and no mark in
the libraries leaves its phase out.

Run directly with:
    python3 scripts/tasks/test_transitional_marks.py
"""

import io
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import transitional_marks as tm

LISTED = "src/serialization/parse_json.h"


class Marks(unittest.TestCase):
    def run_on(
        self, files: dict[str, str], table: dict[str, str] | None = None
    ) -> tuple[int, str]:
        """The script's exit code and output over a tree of @p files, checked against @p table."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for rel, text in files.items():
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text)
            out = io.StringIO()
            with redirect_stdout(out):
                code = tm.check(root, table if table is not None else {LISTED: "C"})
            return code, out.getvalue()

    def test_a_listed_file_without_its_mark_fails_naming_it(self):
        code, out = self.run_on({LISTED: "/// @brief Parse JSON.\n"})
        self.assertEqual(code, 1)
        self.assertIn(LISTED, out)

    def test_a_listed_file_marked_with_its_phase_passes(self):
        code, out = self.run_on(
            {
                LISTED: "// Transitional, removed by C: the device's songs load through the tree.\n"
            }
        )
        self.assertEqual(code, 0, out)

    def test_a_mark_naming_another_phase_fails(self):
        code, out = self.run_on(
            {LISTED: "// Transitional, removed by B: wrong phase.\n"}
        )
        self.assertEqual(code, 1)
        self.assertIn(LISTED, out)

    def test_a_listed_file_that_is_gone_fails(self):
        code, out = self.run_on({})
        self.assertEqual(code, 1)
        self.assertIn(LISTED, out)

    def test_a_stray_mark_with_no_phase_fails(self):
        files = {
            LISTED: "// Transitional, removed by C: why.\n",
            "src/music/x.h": "/// Transitional: until later.\n",
        }
        code, out = self.run_on(files)
        self.assertEqual(code, 1)
        self.assertIn("src/music/x.h:1", out)

    def test_a_mark_in_the_app_is_not_checked(self):
        files = {
            LISTED: "// Transitional, removed by C: why.\n",
            "src/deluge/x.cpp": "// Transitional: the app's own.\n",
        }
        code, out = self.run_on(files)
        self.assertEqual(code, 0, out)

    def test_the_word_used_otherwise_is_not_a_mark(self):
        files = {
            LISTED: "// Transitional, removed by C: why.\n",
            "src/synth/e.h": "/// **Transitional seam:** a seam.\n",
        }
        code, out = self.run_on(files)
        self.assertEqual(code, 0, out)


if __name__ == "__main__":
    unittest.main()
