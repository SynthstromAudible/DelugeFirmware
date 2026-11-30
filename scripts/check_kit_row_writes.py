"""A kit's list of drums follows its records: only the kit-row reconciler splices it.

Every splice of a kit's drum list goes through `noteDrumListEdit` (model/instrument/kit.cpp). The reconciler's own,
`Kit::relink_drums`, is the one meant to stay; every other is a writer the records do not see yet, and their number may
only fall (KIT_ROW_SPLICES below). No file but kit.cpp assigns a kit's `firstDrum`.

Gate kit-row-writes:
    only the kit-row reconciler splices a kit's drum list (Kit::relink_drums): the other splices, writers not yet moved
    onto the records, may only fall in number, and no file but kit.cpp assigns a kit's firstDrum
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KIT = ROOT / "src/deluge/model/instrument/kit.cpp"
# The splices outside Kit::relink_drums that remain, each for a kit no song's records hold (one being read, or a
# preset not yet in a song), which keeps its own list until it joins one: addDrum's link, removeDrumFromLinkedList, and
# the save's relink. Never raise it.
KIT_ROW_SPLICES = 3


def _strip_comments(text: str) -> str:
    """@p text without comments and with string and character literals emptied (a brace in one is not a block's)."""
    text = re.sub(
        r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.DOTALL
    )
    text = re.sub(r'"(?:\\.|[^"\\])*"', '""', text)
    text = re.sub(r"'(?:\\.|[^'\\])'", "''", text)
    return re.sub(r"//[^\n]*", "", text)


def _function_spans(text: str) -> list[tuple[str, int, int]]:
    """(name, start, end) of each `Kit::name(...) {` body in @p text, by brace depth."""
    spans = []
    for match in re.finditer(r"\bKit::(\w+)\s*\([^;{]*\)\s*(?:const\s*)?\{", text):
        depth, at = 1, match.end()
        while depth and at < len(text):
            depth += {"{": 1, "}": -1}.get(text[at], 0)
            at += 1
        spans.append((match.group(1), match.start(), at))
    return spans


def main() -> int:
    text = _strip_comments(KIT.read_text())
    spans = _function_spans(text)
    splices = []
    for call in re.finditer(r"(?<!void )\bnoteDrumListEdit\s*\(", text):
        owner = next(
            (name for name, start, end in spans if start <= call.start() < end), None
        )
        if owner != "relink_drums":
            line = text.count("\n", 0, call.start()) + 1
            splices.append(f"kit.cpp:{line} ({owner})")
    failed = False
    if len(splices) > KIT_ROW_SPLICES:
        print(
            f"kit-row-writes: {len(splices)} splices outside Kit::relink_drums, more than {KIT_ROW_SPLICES}:"
        )
        for site in splices:
            print(f"  {site}")
        failed = True
    elif len(splices) < KIT_ROW_SPLICES:
        print(
            f"kit-row-writes: {len(splices)} splices now: lower KIT_ROW_SPLICES to {len(splices)}"
        )
        failed = True
    for path in sorted((ROOT / "src").rglob("*.cpp")) + sorted(
        (ROOT / "src").rglob("*.h")
    ):
        if path == KIT:
            continue
        stripped = _strip_comments(path.read_text(errors="replace"))
        for match in re.finditer(r"(?:->|\.)firstDrum\s*=(?!=)", stripped):
            line = stripped.count("\n", 0, match.start()) + 1
            print(
                f"kit-row-writes: {path.relative_to(ROOT)}:{line} assigns a kit's firstDrum"
            )
            failed = True
    print(f"kit-row-writes: {len(splices)} splices outside the reconciler")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
