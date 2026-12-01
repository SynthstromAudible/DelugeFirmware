"""Nothing reads a kit's drum list but the kit's own list functions: every other reader reads the rows record and the
drum pool.

A kit's order is its rows record and its drums are a pool by id (model/instrument/drum_pool.h). The list
(`Kit::firstDrum`, `Drum::next`) remains only until its last readers move; their number may only fall
(KIT_DRUM_LIST_READS below). Reads inside the kit's list functions (the constructor and destructor, `list_of`,
`relink_drums`, `addDrum`, `removeDrumFromLinkedList`, `sync_pool`) are the list's own and are not counted.

Gate kit-drum-list:
    nothing reads a kit's drum list but the kit's own list functions: the remaining readers, still to move onto the rows
    record and the drum pool, may only fall in number
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KIT = ROOT / "src/deluge/model/instrument/kit.cpp"
# The kit's list functions, whose reads are the list's own.
LIST_FUNCTIONS = {
    "Kit",
    "~Kit",
    "list_of",
    "relink_drums",
    "addDrum",
    "removeDrumFromLinkedList",
    "sync_pool",
}
# The reads of a kit's firstDrum outside its list functions. Never raise it.
KIT_DRUM_LIST_READS = 166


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
    for match in re.finditer(
        r"\bKit::(~?\w+)\s*\([^;{]*\)\s*(?:const\s*)?(?::[^{]*)?\{", text
    ):
        depth, at = 1, match.end()
        while depth and at < len(text):
            depth += {"{": 1, "}": -1}.get(text[at], 0)
            at += 1
        spans.append((match.group(1), match.start(), at))
    return spans


def reads(root: Path = ROOT) -> list[str]:
    """Every read of a kit's firstDrum outside the kit's list functions, as `path:line (function)`."""
    found = []
    for path in (
        sorted(root.glob("src/**/*.cpp"))
        + sorted(root.glob("src/**/*.h"))
        + sorted(root.glob("tests/**/*.cpp"))
        + sorted(root.glob("tests/**/*.h"))
    ):
        text = _strip_comments(path.read_text(errors="replace"))
        if path.name == "kit.h" and path.parent.name == "instrument":
            continue  # the declaration
        spans = (
            _function_spans(text)
            if path == root / "src/deluge/model/instrument/kit.cpp"
            else []
        )
        for match in re.finditer(r"(?:->|\.)firstDrum\b", text):
            owner = next(
                (name for name, start, end in spans if start <= match.start() < end),
                None,
            )
            if owner in LIST_FUNCTIONS:
                continue
            line = text.count("\n", 0, match.start()) + 1
            found.append(
                f"{path.relative_to(root)}:{line}" + (f" ({owner})" if owner else "")
            )
        if path == root / "src/deluge/model/instrument/kit.cpp":
            for match in re.finditer(r"(?<![.>\w])firstDrum\b", text):
                owner = next(
                    (
                        name
                        for name, start, end in spans
                        if start <= match.start() < end
                    ),
                    None,
                )
                if owner in LIST_FUNCTIONS:
                    continue
                line = text.count("\n", 0, match.start()) + 1
                found.append(
                    f"{path.relative_to(root)}:{line}"
                    + (f" ({owner})" if owner else "")
                )
    return found


def main() -> int:
    found = reads()
    if len(found) > KIT_DRUM_LIST_READS:
        print(
            f"kit-drum-list: {len(found)} reads of a kit's drum list, more than {KIT_DRUM_LIST_READS}:"
        )
        for site in found:
            print(f"  {site}")
        return 1
    if len(found) < KIT_DRUM_LIST_READS:
        print(
            f"kit-drum-list: {len(found)} reads now: lower KIT_DRUM_LIST_READS to {len(found)}"
        )
        return 1
    print(f"kit-drum-list: {len(found)} reads of a kit's drum list")
    return 0


if __name__ == "__main__":
    sys.exit(main())
