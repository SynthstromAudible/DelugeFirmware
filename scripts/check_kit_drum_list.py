"""A kit has no drum list: its order is its rows record, and its drums are a pool by id.

A kit's rows live in the records (its track's, or the kit's own while no track holds them), and its runtime drums in its
`DrumPool` (model/instrument/drum_pool.h), keyed by id. Nothing names a list of drums: no `firstDrum` member or read, no
`Drum::next`, and no file key naming a kit row's drum by its position (`drumIndex`; a kit's selected drum is still saved
by position, `selectedDrumIndex`, which is allowed by name). The key is looked for in src: a test may name it to show
it is gone. A reader may name it only to refuse it, `if (<node>.find("drumIndex") != nullptr) { return
Error::FILE_UNSUPPORTED; }`: the form is tools/deluge-upgrade's to convert, and a load that meets it fails.

Gate kit-drum-list:
    a kit has no drum list: no firstDrum, no Drum::next, and no drumIndex key but a load's refusal of it; its order
    is its rows record and its drums a pool by id
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DRUM_H = ROOT / "src/deluge/model/drum/drum.h"


def _strip_comments(text: str) -> str:
    """@p text without comments (string literals kept: a file key is one)."""
    text = re.sub(
        r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.DOTALL
    )
    return re.sub(r"//[^\n]*", "", text)


# A reader refusing the position key: the one form of it src may hold.
_REFUSAL = re.compile(
    r'if\s*\(\s*\w+\s*\.\s*find\s*\(\s*"drumIndex"\s*\)\s*!=\s*nullptr\s*\)\s*\{\s*'
    r"return\s+Error::FILE_UNSUPPORTED\s*;\s*\}"
)


def findings(root: Path = ROOT) -> list[str]:
    """Every list read or position-named row key in src and tests, as `path:line what`."""
    found = []
    for path in sorted(
        p
        for pattern in ("src/**/*.cpp", "src/**/*.h", "tests/**/*.cpp", "tests/**/*.h")
        for p in root.glob(pattern)
    ):
        text = _strip_comments(path.read_text(errors="replace"))
        if path.is_relative_to(root / "src"):
            # Blanked line for line, so a finding's line number still holds.
            text = _REFUSAL.sub(lambda m: "\n" * m.group(0).count("\n"), text)
        checks = [(r"(?:->|\.)firstDrum\b", "reads a kit's drum list")]
        if path.is_relative_to(
            root / "src"
        ):  # a test may name the key to show it is gone
            checks.append((r'"drumIndex"', "names a kit row's drum by its position"))
        for pattern, what in checks:
            for match in re.finditer(pattern, text):
                line = text.count("\n", 0, match.start()) + 1
                found.append(f"{path.relative_to(root)}:{line} {what}")
    drum_h = _strip_comments(DRUM_H.read_text())
    if re.search(r"\bDrum\s*\*\s*next\b", drum_h):
        found.append(f"{DRUM_H.relative_to(root)} declares Drum::next")
    return found


def main() -> int:
    found = findings()
    for site in found:
        print(f"kit-drum-list: {site}")
    print(f"kit-drum-list: {len(found)} findings")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
