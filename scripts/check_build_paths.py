"""Only CMake compiles our C++: a header any compile reaches may then import any of our modules.

Refused:
- a Cargo build script (build.rs) that compiles C++ with cc::Build (`.cpp(true)`), but for ALLOWED;
- a script under tests/, tools/ or scripts/ that runs a C++ compiler (clang++, g++, c++, $CXX, ${CXX...}) on a .c or
  .cpp under src/ or tests/, on one line. A compile spread over several lines, or a compiler held in a variable of
  another name, is not seen. A Python test module (test_*.py) is not read: the compile lines in one are data, the
  compile databases the scripts it tests parse.

Usage:
    scripts/check_build_paths.py    # report every finding; exit 1 if any
"""

from __future__ import annotations

import os
import re
import sys
from collections.abc import Iterator
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
# The frozen legacy MIDI oracle: it includes only its own headers and leaves with its gate.
ALLOWED = ["tests/component/differential/midi_wire_differential/build.rs"]
CC_CPP = re.compile(r"\.cpp\(\s*true\s*\)")
COMPILER = r"(?:\bclang\+\+|\bg\+\+|\bc\+\+|\$\{?CXX\b)"
OUR_SOURCE = r"(?:^|[\s\"'/}])(?:src|tests)/[\w./-]*\.(?:c|cpp)\b"
SCRIPT_COMPILE = re.compile(rf"{COMPILER}.*{OUR_SOURCE}")
SCRIPT_SUFFIXES = {".sh", ".py", ".bash"}
SCRIPT_ROOTS = {"tests", "tools", "scripts"}
# Directories never read: build output, fetched and vendored code, and hidden directories (worktrees among them).
SKIP = {"third_party", "build", "target", "toolchain", "node_modules"}


@dataclass(frozen=True)
class Finding:
    path: Path
    line: int
    why: str


# This checker names compilers and sources in its patterns.
SELF = Path(__file__).name


def _files(root: Path) -> Iterator[Path]:
    for directory, subdirs, names in os.walk(root):
        subdirs[:] = [d for d in subdirs if d not in SKIP and not d.startswith(".")]
        for name in names:
            yield (Path(directory) / name).relative_to(root)


def _is_test_module(rel: Path) -> bool:
    return rel.suffix == ".py" and rel.name.startswith("test_")


def _first_match(path: Path, pattern: re.Pattern[str]) -> int | None:
    for number, text in enumerate(
        path.read_text(errors="replace").splitlines(), start=1
    ):
        if pattern.search(text):
            return number
    return None


def findings(root: Path = REPO) -> list[Finding]:
    """Every build script and script under `root` that compiles our C++ outside CMake."""
    found = []
    for rel in _files(root):
        if rel.name == "build.rs":
            if rel.as_posix() in ALLOWED:
                continue
            if (line := _first_match(root / rel, CC_CPP)) is not None:
                found.append(
                    Finding(
                        rel,
                        line,
                        "a build script compiles C++: make it a CMake library",
                    )
                )
        elif (
            rel.name != SELF
            and rel.suffix in SCRIPT_SUFFIXES
            and rel.parts[0] in SCRIPT_ROOTS
            and not _is_test_module(rel)
        ):
            if (line := _first_match(root / rel, SCRIPT_COMPILE)) is not None:
                found.append(
                    Finding(
                        rel, line, "a script compiles our C++: make it a CMake target"
                    )
                )
    return sorted(found, key=lambda f: f.path)


def main() -> int:
    found = findings()
    for f in found:
        print(f"{f.path}:{f.line}: {f.why}")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
