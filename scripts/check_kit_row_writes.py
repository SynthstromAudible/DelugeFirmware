"""A kit's drum pool follows its records: only the kit-row reconciler writes the pool of a kit on a track.

Every write of a kit's drum pool but its teardown (~Kit) goes through `noteDrumListEdit` (model/instrument/kit.cpp), and
no pool write (`pool_.add`, `assign`, `take`) is made outside a function that calls it. The reconciler's own,
`Kit::relink_drums`, is the one for a kit whose rows a track's record holds; every other is a write to a kit that holds
its rows itself (one being read, or a preset not yet on a track), which writes its own rows with it. Their number may
only fall (KIT_ROW_SPLICES below).

Gate kit-row-writes:
    only the kit-row reconciler writes the drum pool of a kit on a track (Kit::relink_drums): the writes of a kit that
    holds its rows itself may only fall in number
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KIT = ROOT / "src/deluge/model/instrument/kit.cpp"
# The pool writes outside Kit::relink_drums that remain, each for a kit that holds its rows itself: addDrum's, the
# removal's (remove_from_pool), and the save's prune. Never raise it.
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
    for match in re.finditer(
        r"\bKit::(~?\w+)\s*\([^;{]*\)\s*(?:const\s*)?(?:noexcept\s*)?(?::[^{]*)?\{",
        text,
    ):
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
    # A pool write is made only where its write is noted (a function calling noteDrumListEdit), or in teardown
    noting = {
        name
        for name, start, end in spans
        if re.search(r"(?<!void )\bnoteDrumListEdit\s*\(", text[start:end])
    } | {"~Kit"}
    for write in re.finditer(r"\bpool_\.(?:add|assign|take)\s*\(", text):
        owner = next(
            (name for name, start, end in spans if start <= write.start() < end), None
        )
        if owner not in noting:
            line = text.count("\n", 0, write.start()) + 1
            print(f"kit-row-writes: kit.cpp:{line} ({owner}) writes the pool unnoted")
            failed = True
    if len(splices) > KIT_ROW_SPLICES:
        print(
            f"kit-row-writes: {len(splices)} pool writes outside Kit::relink_drums, more than {KIT_ROW_SPLICES}:"
        )
        for site in splices:
            print(f"  {site}")
        failed = True
    elif len(splices) < KIT_ROW_SPLICES:
        print(
            f"kit-row-writes: {len(splices)} pool writes now: lower KIT_ROW_SPLICES to {len(splices)}"
        )
        failed = True
    print(f"kit-row-writes: {len(splices)} pool writes outside the reconciler")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
