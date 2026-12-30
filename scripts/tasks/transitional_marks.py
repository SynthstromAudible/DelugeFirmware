#! /usr/bin/env python3
"""The transitional-marks gate: every transitional part of the serialization rewrite (its design's item 14) says, in a
one-line comment, the phase that removes it, and no such mark in the libraries leaves its phase out.

A mark is a line saying `Transitional, removed by <phase>` (or `Transitional: … removed by <phase>`, any case), the
phase one of A2, B, C or D. Each file in TABLE must hold a mark naming its phase. Under src/, outside src/deluge (the
app keeps its own notes), a line that opens a mark (`Transitional,` or `Transitional:`) must name a phase.

Usage:
    python3 scripts/tasks/transitional_marks.py

Exit codes: 0 every part marked; 1 a part unmarked, marked with another phase, or a mark without a phase (each printed).

Gate transitional-marks:
    each file of TABLE (the design's item 14: Value's kept number text, the XML reader and tree helpers, the hand codecs
    on Value, the tree backend on the device, the legacy Value callers in src/project and in src/deluge's load and
    save) holds a one-line comment naming the phase that removes it, and no transitional mark under src/ outside
    src/deluge leaves its phase out
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]

PHASES = ("A2", "B", "C", "D")

# Each transitional part's file, and the phase that removes it.
TABLE: dict[str, str] = {
    # Value's kept number text: the legacy readers read values as text.
    "src/serialization/value/tree.cppm": "A2",
    # parse_xml and tree.h's legacy helpers: main's XML still loads in the firmware.
    "src/serialization/parse_xml.h": "B",
    "src/serialization/tree.h": "B",
    # The hand codecs on Value (instrument, cable, chain): the legacy load of main's files.
    "src/instruments/classic/codec.h": "B",
    "src/instruments/classic/cable_codec.h": "B",
    "src/effects/codec.h": "B",
    "src/effects/chain.h": "B",
    # The tree backend on the device: the firmware's songs load through the tree.
    "src/serialization/schema/value_reader.h": "C",
    "src/serialization/schema/value_writer.h": "C",
    "src/serialization/schema/value_codec.h": "C",
    "src/serialization/parse_json.h": "C",
    "src/serialization/write_json.h": "C",
    # The legacy Value callers in src/project: today's decoders and readers.
    "src/project/song_codec.h": "B",
    "src/project/document.h": "B",
    "src/project/structure_codec.h": "B",
    "src/project/arp_codec.h": "B",
    "src/project/automation_codec.h": "B",
    # The legacy Value callers in src/deluge: the document load and save paths that hold a whole Value tree.
    "src/deluge/storage/tree_document.cpp": "B",
    "src/deluge/storage/value_serializer.cpp": "B",
    "src/deluge/storage/load/instrument_load.cpp": "B",
    "src/deluge/storage/storage_manager.cpp": "B",
    "src/deluge/model/project_bridge/song_serialization.cpp": "B",
}

_MARK = re.compile(r"transitional\b.*\bremoved by (A2|B|C|D)\b", re.IGNORECASE)
_OPENS_MARK = re.compile(r"\btransitional\s*[,:]", re.IGNORECASE)
_SOURCES = {".h", ".hpp", ".cpp", ".c", ".cc", ".inc"}


def _phases_marked(text: str) -> set[str]:
    return {
        m.group(1).upper() for line in text.splitlines() if (m := _MARK.search(line))
    }


def check(root: Path, table: dict[str, str] = TABLE) -> int:
    """Check the tree at @p root against @p table; print each failure. Returns the exit code."""
    failures: list[str] = []
    for rel, phase in sorted(table.items()):
        path = root / rel
        if not path.is_file():
            failures.append(
                f"{rel}: listed as transitional (removed by {phase}) but missing"
            )
            continue
        if phase not in _phases_marked(
            path.read_text(encoding="utf-8", errors="replace")
        ):
            failures.append(f"{rel}: no 'Transitional, removed by {phase}' mark")
    src = root / "src"
    app = src / "deluge"
    if src.is_dir():
        for path in sorted(src.rglob("*")):
            if path.suffix not in _SOURCES or not path.is_file() or app in path.parents:
                continue
            for number, line in enumerate(
                path.read_text(encoding="utf-8", errors="replace").splitlines(), 1
            ):
                if _OPENS_MARK.search(line) and not _MARK.search(line):
                    failures.append(
                        f"{path.relative_to(root)}:{number}: a transitional mark names no phase "
                        f"(say 'removed by' one of {', '.join(PHASES)})"
                    )
    for failure in failures:
        print(failure)
    if failures:
        print(f"transitional-marks: {len(failures)} finding(s)")
        return 1
    print(f"transitional-marks: {len(table)} parts marked")
    return 0


def main() -> int:
    return check(REPO)


if __name__ == "__main__":
    sys.exit(main())
