#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Convert the legacy strings (src/deluge/gui/l10n) into the ui/l10n catalog, once. Run from the repository root.

Reads strings.h (the ids, in their order), english.json (the texts) and short_label.h (the narrow-column labels), and
writes src/ui/l10n/catalog/english.json, the catalog keyed by CamelCase id in strings.h's order, and
src/ui/l10n/catalog/legacy_names.json, each key's legacy enumerator, which scripts/codemods/l10n_respell.py reads.
Its inputs, the legacy strings, are deleted, so it no longer runs on the tree: it stays beside the respell as the
definition of how each key derives from its legacy name, and goes with the respell and legacy_names.json.

A key is the legacy name without its STRING_FOR_ prefix, each underscore-separated word capitalised
(STRING_FOR_ERROR_SD_CARD -> ErrorSdCard), a leading number word swapped with the next (STRING_FOR_12DB_LADDER ->
Ladder12db); EMPTY_STRING is Empty. Two ids that would share a key, and an id with no
English text, are refused.
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

PREFIX = "STRING_FOR_"
END_MARKER = "STRING_LAST"

_ENUM_BODY = re.compile(r"enum\s+class\s+String\b[^{]*\{(?P<body>.*?)\}", re.DOTALL)
_ENUMERATOR = re.compile(r"^\s*(?P<name>[A-Z][A-Z0-9_]*)\s*(?:=[^,]*)?,?\s*(?://.*)?$")
_LINE_COMMENT = re.compile(r"//[^\n]*")
_SHORT_ROW = re.compile(
    r"\{\s*(?P<name>[A-Z][A-Z0-9_]*)\s*,\s*\"(?P<label>[^\"]*)\"\s*\}"
)


class CatalogError(Exception):
    """The legacy strings cannot be converted as they stand."""


def camel_name(legacy: str) -> str:
    """The catalog key for a legacy enumerator."""
    if legacy == "EMPTY_STRING":
        return "Empty"
    words = [word for word in legacy.removeprefix(PREFIX).split("_") if word]
    # An identifier cannot begin with a digit: 12DB_LADDER -> Ladder12db.
    if len(words) > 1 and words[0][:1].isdigit():
        words[0], words[1] = words[1], words[0]
    return "".join(word[:1].upper() + word[1:].lower() for word in words)


def _legacy_ids(strings_h: str) -> list[str]:
    body = _ENUM_BODY.search(_LINE_COMMENT.sub("", strings_h))
    if body is None:
        raise CatalogError("strings.h holds no `enum class String`")
    names = []
    for line in body.group("body").splitlines():
        match = _ENUMERATOR.match(line)
        if match and match.group("name") != END_MARKER:
            names.append(match.group("name"))
    return names


def convert(
    strings_h: Path, english_json: Path, short_label_h: Path
) -> tuple[dict, dict]:
    """The catalog and the legacy-name map, both in strings.h's order."""
    texts = json.loads(english_json.read_text())["strings"]
    shorts = {
        m.group("name"): m.group("label")
        for m in _SHORT_ROW.finditer(short_label_h.read_text())
    }
    catalog: dict[str, str | dict[str, str]] = {}
    legacy: dict[str, str] = {}
    for name in _legacy_ids(strings_h.read_text()):
        key = camel_name(name)
        if key in legacy:
            raise CatalogError(f"{name} and {legacy[key]} would both be {key}")
        if name not in texts:
            raise CatalogError(f"{name} has no English text")
        legacy[key] = name
        text = texts[name]
        catalog[key] = {"text": text, "short": shorts[name]} if name in shorts else text
    unknown = set(shorts) - set(legacy.values())
    if unknown:
        raise CatalogError(
            f"short labels for ids strings.h does not hold: {sorted(unknown)}"
        )
    return catalog, legacy


def main() -> int:
    legacy_dir = Path("src/deluge/gui/l10n")
    out_dir = Path("src/ui/l10n/catalog")
    try:
        catalog, legacy = convert(
            legacy_dir / "strings.h",
            legacy_dir / "english.json",
            legacy_dir / "short_label.h",
        )
    except CatalogError as error:
        print(f"l10n_catalog: {error}", file=sys.stderr)
        return 1
    out_dir.mkdir(parents=True, exist_ok=True)
    for name, data in (("english.json", catalog), ("legacy_names.json", legacy)):
        (out_dir / name).write_text(
            json.dumps(data, indent=2, ensure_ascii=False) + "\n"
        )
    short_count = sum(1 for value in catalog.values() if isinstance(value, dict))
    print(f"l10n_catalog: {len(catalog)} entries, {short_count} short labels")
    return 0


if __name__ == "__main__":
    sys.exit(main())
