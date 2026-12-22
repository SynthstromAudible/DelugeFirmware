# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for generate.py: the catalog into the TextId partition and the packed English table.

Gate l10n-generate-selftest:
    the generator writes every text byte for byte, NUL-terminated, at the offsets it records, and refuses a duplicate
    or malformed key, a catalog not led by Empty, an over-long short label and text past 64 KiB
"""

from __future__ import annotations

import codecs
import json
import re
import unittest

from generate import GenerateError, generate

CATALOG = {
    "Empty": "",
    "ErrorSdCard": "SD card error",
    "Alternate": {"text": "Alternate", "short": "ALT"},
}
LEGACY = {
    "Empty": "EMPTY_STRING",
    "ErrorSdCard": "STRING_FOR_ERROR_SD_CARD",
    "Alternate": "STRING_FOR_ALTERNATE",
}


def _pairs(text: str) -> list[tuple[str, str]]:
    return json.loads(text, object_pairs_hook=list)


def _blob(table: str) -> bytes:
    """The bytes of kEnglishText: its adjacent literals joined, escapes decoded, the literal's own NUL dropped."""
    body = re.search(r"kEnglishText\[\]\s*=\s*(.*?);", table, re.DOTALL)
    assert body is not None, table
    pieces = re.findall(r'"((?:\\.|[^"\\])*)"', body.group(1))
    return b"".join(codecs.escape_decode(piece.encode("ascii"))[0] for piece in pieces)


def _offsets(table: str) -> list[int]:
    body = re.search(r"kEnglishOffsets\{\{(.*?)\}\}", table, re.DOTALL)
    assert body is not None, table
    return [int(n) for n in re.findall(r"\d+", body.group(1))]


class Emits(unittest.TestCase):
    def test_every_text_sits_at_its_offset_with_a_nul_after_it(self):
        _, table = generate(CATALOG, LEGACY)
        blob, offsets = _blob(table), _offsets(table)
        self.assertEqual(len(offsets), len(CATALOG) + 1)
        texts = [blob[offsets[i] : offsets[i + 1] - 1] for i in range(len(CATALOG))]
        self.assertEqual(texts, [b"", b"SD card error", b"Alternate"])
        self.assertEqual(
            [blob[offsets[i + 1] - 1] for i in range(len(CATALOG))], [0, 0, 0]
        )

    def test_quotes_backslashes_tabs_and_utf8_survive_as_escapes(self):
        text = 'say "hi"\\ \tcaf\u00e9'
        _, table = generate({"Empty": "", "Odd": text}, None)
        self.assertEqual(_blob(table), b"\0" + text.encode("utf-8") + b"\0")
        literal = re.search(r"kEnglishText\[\]\s*=\s*(.*?);", table, re.DOTALL).group(1)
        quoted = "".join(re.findall(r'"((?:\\.|[^"\\])*)"', literal))
        self.assertNotIn("\t", quoted)
        self.assertIn("\\303\\251", quoted)

    def test_the_ids_are_the_keys_in_order(self):
        ids, _ = generate(CATALOG, None)
        body = re.search(
            r"enum class TextId : std::uint16_t \{(.*?)\};", ids, re.DOTALL
        ).group(1)
        self.assertEqual(
            re.findall(r"^\s*(\w+),", body, re.MULTILINE),
            ["Empty", "ErrorSdCard", "Alternate"],
        )
        self.assertIn("kTextCount = 3", ids)

    def test_legacy_aliases_follow_when_asked_for(self):
        ids, _ = generate(CATALOG, LEGACY)
        self.assertIn("STRING_FOR_ERROR_SD_CARD = ErrorSdCard,", ids)
        self.assertIn("EMPTY_STRING = Empty,", ids)

    def test_no_aliases_without_legacy_names(self):
        ids, _ = generate(CATALOG, None)
        self.assertNotIn("STRING_FOR_", ids)

    def test_a_short_label_is_listed_by_id(self):
        _, table = generate(CATALOG, LEGACY)
        self.assertRegex(table, r"\{TextId::Alternate, \d+\}")


class Refuses(unittest.TestCase):
    def test_a_duplicate_key(self):
        with self.assertRaisesRegex(GenerateError, "Again"):
            generate(_pairs('[["Empty", ""], ["Again", "a"], ["Again", "b"]]'), None)

    def test_a_key_that_is_not_camel_case(self):
        with self.assertRaisesRegex(GenerateError, "not_camel"):
            generate({"Empty": "", "not_camel": "x"}, None)

    def test_more_than_64_kib_of_text(self):
        with self.assertRaisesRegex(GenerateError, "Huge"):
            generate({"Empty": "", "Huge": "x" * 70_000}, None)

    def test_a_short_label_longer_than_four(self):
        with self.assertRaisesRegex(GenerateError, "Wide"):
            generate({"Empty": "", "Wide": {"text": "Wide", "short": "WIDER"}}, None)

    def test_a_catalog_not_led_by_empty(self):
        with self.assertRaisesRegex(GenerateError, "First"):
            generate({"First": "x", "Empty": ""}, None)

    def test_a_legacy_name_for_a_key_the_catalog_lacks(self):
        with self.assertRaisesRegex(GenerateError, "Gone"):
            generate(
                {"Empty": ""}, {"Empty": "EMPTY_STRING", "Gone": "STRING_FOR_GONE"}
            )


if __name__ == "__main__":
    unittest.main()
