#!/usr/bin/env python3
"""The upgrader's built-in scale ids against the firmware's: the same ids, in the same order.

A song's `disabledPresetScales` bit n is the n-th built-in scale; `tools/deluge-upgrade` names each set bit by
`scale_ids.rs`'s table, and the firmware reads the names back through `src/music/core/scales.cppm`'s `kBuiltInScaleDefs`.
A scale added, removed or moved in one table and not the other would disable the wrong scales in every converted
song, so this refuses any difference.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIRMWARE_TABLE = ROOT / "src/music/core/scales.cppm"
UPGRADER_TABLE = ROOT / "tools/deluge-upgrade/src/scale_ids.rs"


def firmware_ids(text: str) -> list[str]:
    """The ids of `kBuiltInScaleDefs`, in order."""
    start = text.index("kBuiltInScaleDefs")
    end = text.index("}};", start)
    return re.findall(r'\.id\s*=\s*"([A-Za-z0-9]+)"', text[start:end])


def upgrader_ids(text: str) -> list[str]:
    """The ids of `BUILT_IN_SCALE_IDS`, in order."""
    start = text.index("BUILT_IN_SCALE_IDS")
    end = text.index("];", start)
    return re.findall(r'"([A-Za-z0-9]+)"', text[start:end])


def main() -> int:
    firmware = firmware_ids(FIRMWARE_TABLE.read_text())
    upgrader = upgrader_ids(UPGRADER_TABLE.read_text())
    if not firmware:
        print(
            f"check_scale_ids: no ids found in {FIRMWARE_TABLE.relative_to(ROOT)}",
            file=sys.stderr,
        )
        return 1
    if firmware != upgrader:
        print(
            "check_scale_ids: the upgrader's scale ids differ from the firmware's",
            file=sys.stderr,
        )
        for bit in range(max(len(firmware), len(upgrader))):
            fw = firmware[bit] if bit < len(firmware) else "-"
            up = upgrader[bit] if bit < len(upgrader) else "-"
            marker = "" if fw == up else "   <- differs"
            print(
                f"  bit {bit:2}: firmware {fw:16} upgrader {up}{marker}",
                file=sys.stderr,
            )
        return 1
    print(
        f"OK: the upgrader names the {len(firmware)} built-in scales as the firmware does"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
