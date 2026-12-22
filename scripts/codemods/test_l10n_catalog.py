# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for l10n_catalog.py: the one-time conversion of the legacy strings into the ui/l10n catalog.

Gate l10n-catalog-selftest:
    the legacy string ids convert to CamelCase keys deterministically, in strings.h's order, refusing two ids that
    would share a key, and each short label lands on its string
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from l10n_catalog import CatalogError, camel_name, convert

STRINGS_H = """#pragma once
namespace deluge::l10n {
enum class String : size_t {
	EMPTY_STRING,

	// Errors
	STRING_FOR_ERROR_SD_CARD,
	STRING_FOR_ALTERNATE,
	STRING_FOR_LFO1_RATE,

	STRING_LAST
};
}
"""

ENGLISH_JSON = """{
  "type_name": "english",
  "language_name": "English",
  "strings": {
    "STRING_FOR_LFO1_RATE": "LFO1 rate",
    "EMPTY_STRING": "",
    "STRING_FOR_ALTERNATE": "Alternate",
    "STRING_FOR_ERROR_SD_CARD": "SD card error"
  }
}
"""

SHORT_LABEL_H = """
inline constexpr auto kShortLabels = [] {
	using enum String;
	return std::to_array<std::pair<String, std::string_view>>({
	    {STRING_FOR_ALTERNATE, "ALT"},
	});
}();
"""


def _convert(
    strings_h: str = STRINGS_H, english: str = ENGLISH_JSON, shorts: str = SHORT_LABEL_H
):
    with tempfile.TemporaryDirectory() as d:
        root = Path(d)
        (root / "strings.h").write_text(strings_h)
        (root / "english.json").write_text(english)
        (root / "short_label.h").write_text(shorts)
        return convert(
            root / "strings.h", root / "english.json", root / "short_label.h"
        )


class Names(unittest.TestCase):
    def test_the_prefix_goes_and_each_word_is_capitalised(self):
        self.assertEqual(camel_name("STRING_FOR_ERROR_SD_CARD"), "ErrorSdCard")

    def test_the_empty_string_is_empty(self):
        self.assertEqual(camel_name("EMPTY_STRING"), "Empty")

    def test_digits_stay_in_their_word(self):
        self.assertEqual(camel_name("STRING_FOR_LFO1_RATE"), "Lfo1Rate")

    def test_only_the_leading_prefix_goes(self):
        self.assertEqual(camel_name("STRING_FOR_STRING_ERROR"), "StringError")

    def test_a_leading_number_moves_after_the_next_word(self):
        self.assertEqual(camel_name("STRING_FOR_12DB_LADDER"), "Ladder12db")
        self.assertEqual(camel_name("STRING_FOR_24DB_LADDER_SHORT"), "Ladder24dbShort")


class Conversion(unittest.TestCase):
    def test_keys_follow_strings_h_order_not_the_json(self):
        catalog, _ = _convert()
        self.assertEqual(
            list(catalog), ["Empty", "ErrorSdCard", "Alternate", "Lfo1Rate"]
        )

    def test_a_brace_in_a_comment_does_not_end_the_enum(self):
        braced = STRINGS_H.replace(
            "\t// Errors\n", '\t// Errors, as `Ui ui{"x"}` shows them\n'
        )
        catalog, _ = _convert(strings_h=braced)
        self.assertEqual(
            list(catalog), ["Empty", "ErrorSdCard", "Alternate", "Lfo1Rate"]
        )

    def test_texts_carry_over(self):
        catalog, _ = _convert()
        self.assertEqual(catalog["ErrorSdCard"], "SD card error")

    def test_a_short_label_lands_on_its_string(self):
        catalog, _ = _convert()
        self.assertEqual(catalog["Alternate"], {"text": "Alternate", "short": "ALT"})

    def test_the_legacy_names_map_back(self):
        _, legacy = _convert()
        self.assertEqual(legacy["ErrorSdCard"], "STRING_FOR_ERROR_SD_CARD")
        self.assertEqual(legacy["Empty"], "EMPTY_STRING")

    def test_two_ids_that_share_a_key_are_refused(self):
        clash = STRINGS_H.replace(
            "STRING_FOR_LFO1_RATE,", "STRING_FOR_LFO1_RATE,\n\tSTRING_FOR_ALTERNATE_,"
        )
        english = ENGLISH_JSON.replace(
            '"EMPTY_STRING": "",',
            '"EMPTY_STRING": "",\n    "STRING_FOR_ALTERNATE_": "Alt",',
        )
        with self.assertRaisesRegex(CatalogError, "would both be Alternate"):
            _convert(strings_h=clash, english=english)

    def test_an_id_with_no_english_text_is_refused(self):
        missing = ENGLISH_JSON.replace('"STRING_FOR_ALTERNATE": "Alternate",\n', "")
        with self.assertRaisesRegex(
            CatalogError, "STRING_FOR_ALTERNATE has no English text"
        ):
            _convert(english=missing)


if __name__ == "__main__":
    unittest.main()
