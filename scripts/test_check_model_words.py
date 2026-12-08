# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for check_model_words.py: the model names no plugin's state.

Gate gates-selftest:
    the model-words check finds the runtime's param-collection and cable words in a model file, in the house spelling
    of their enumerators too, and nothing that only contains one
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from check_model_words import matches


class Matching(unittest.TestCase):
    def found(self, text: str) -> list[str]:
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "a.h").write_text(text)
            return [line.rsplit(": ", 1)[1] for line in matches(Path(d))]

    def test_the_param_collection_kinds_are_found_in_their_house_spelling(self):
        self.assertEqual(
            self.found(
                "auto a = Kind::Patched;\nauto b = Kind::UnpatchedSound;\nauto c = Kind::UnpatchedGlobal;\n"
            ),
            ["Patched", "UnpatchedSound", "UnpatchedGlobal"],
        )

    def test_the_cable_kind_is_found_in_its_house_spelling(self):
        self.assertEqual(self.found("auto k = Kind::PatchCable;\n"), ["PatchCable"])

    def test_a_name_that_only_contains_one_is_not(self):
        self.assertEqual(self.found("PatchCableRow row; int PatchedCount = 0;\n"), [])


if __name__ == "__main__":
    unittest.main()
