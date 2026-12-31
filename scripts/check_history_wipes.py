#! /usr/bin/env python3
"""The census of history wipes: only a song load, a cleared song and the undo logger itself throw away the whole undo
history (`ActionLogger::deleteAllLogs`, or the history's API's `history().clear()` over it). Every other edit keeps it: a gesture's undo is its own step, and a visit
(the sample browser's, the recorder's take) holds its step off the log until it lands.

Usage:
    scripts/check_history_wipes.py          # census of src/, exit 1 on a wipe outside the allowed sites

Gate history-wipes:
    only a song load (two sites in song_loader.cpp), a cleared song (song_actions.cpp), the undo logger itself and the
    history's step store over it (logger_steps.cpp) call deleteAllLogs() or history().clear(), and no port offers the wipe (delete_all_logs): the recorder's take, a slicing, sync scaling and a
    pending overdub's delete keep the history
"""

import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
SUFFIXES = {".h", ".hpp", ".cpp", ".cppm", ".c"}
#: A call or declaration of the wipe: the logger's, a port's, or the history's API's.
WIPE = re.compile(
    r"\b(deleteAllLogs|delete_all_logs)\s*\(|\bhistory\(\)\s*\.\s*clear\s*\("
)
#: The files allowed to wipe, relative to src/, with how many lines name the wipe there.
ALLOWED: dict[str, int] = {
    "deluge/storage/load/song_loader.cpp": 2,  # a song load, and a load that fails part-way
    "deluge/storage/load/song_actions.cpp": 1,  # the song cleared (a new song)
    # the logger: its definition, an undo or redo that failed part-way, and a step it could not keep
    "deluge/model/action/action_logger.cpp": 3,
    "deluge/model/action/action_logger.h": 1,  # its declaration
    "deluge/model/action/logger_steps.cpp": 1,  # the history's step store over the logger: its clear
}


def code_of(line: str) -> str:
    """@p line without a `//` comment."""
    return line.split("//", 1)[0]


def census(src: Path) -> list[str]:
    """Every `path:line: ...` finding under @p src: a wipe outside the allowed sites, or an allowed load site wiping
    a different number of times."""
    found = []
    counts: dict[str, int] = {rel: 0 for rel in ALLOWED}
    for path in sorted(src.rglob("*")):
        if path.suffix not in SUFFIXES or not path.is_file():
            continue
        rel = path.relative_to(src).as_posix()
        for number, line in enumerate(
            path.read_text(errors="replace").splitlines(), start=1
        ):
            if not WIPE.search(code_of(line)):
                continue
            if rel in ALLOWED:
                counts[rel] += 1
            else:
                found.append(
                    f"{path}:{number}: wipes the undo history outside a song load or clear"
                )
    for rel, want in ALLOWED.items():
        if counts[rel] != want:
            found.append(
                f"{src / rel}: names the wipe {counts[rel]} times, the census allows {want}"
            )
    return found


def main() -> int:
    found = census(REPO / "src")
    for line in found:
        print(line)
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
