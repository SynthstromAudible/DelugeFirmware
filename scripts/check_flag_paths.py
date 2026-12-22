#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""No compile definition names a directory of the checkout or of its build.

A definition such as `GOLDEN_ROOT="${CMAKE_CURRENT_LIST_DIR}/golden"` puts the checkout's absolute path into every
compile that has it, so two checkouts of one commit compile those sources differently and neither can reuse the
other's cached objects. A path a spec reads goes in the tree's generated test paths instead
(tests/support/cmake/test_paths.cmake, tests/support/test_paths.h).

Refused, in every CMakeLists.txt and *.cmake: a value that names a directory variable (CMAKE_CURRENT_LIST_DIR,
CMAKE_SOURCE_DIR, CMAKE_BINARY_DIR, PROJECT_SOURCE_DIR, DELUGE_REPO_ROOT, ...) or a generator expression that
yields a directory or a file (`$<TARGET_PROPERTY:t,BINARY_DIR>`, `$<TARGET_FILE:t>`, ...), when it is passed to
target_compile_definitions, add_compile_definitions or add_definitions, or follows a DEFINITIONS or
COMPILE_DEFINITIONS keyword in any other call (deluge_specs_driver, set_property, set_source_files_properties).
A definition built through a variable of another name is not seen.

Usage:
    scripts/check_flag_paths.py    # report every finding; exit 1 if any

Gate flag-paths-selftest:
    no CMake file gives a compile definition a checkout or build directory, and the checker refuses one
"""

from __future__ import annotations

import os
import re
import sys
from collections.abc import Iterator
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
# Directories never read: build output, fetched and vendored code, and hidden directories (worktrees among them).
SKIP = {"third_party", "build", "target", "toolchain", "node_modules"}

DIR_VARIABLES = (
    "CMAKE_CURRENT_LIST_DIR",
    "CMAKE_CURRENT_FUNCTION_LIST_DIR",
    "CMAKE_CURRENT_SOURCE_DIR",
    "CMAKE_CURRENT_BINARY_DIR",
    "CMAKE_SOURCE_DIR",
    "CMAKE_BINARY_DIR",
    "PROJECT_SOURCE_DIR",
    "PROJECT_BINARY_DIR",
    "DELUGE_REPO_ROOT",
    "REPO_ROOT",
)
PATH_VALUE = re.compile(
    r"\$\{(?:" + "|".join(DIR_VARIABLES) + r")\}"
    r"|\$<TARGET_PROPERTY:[^>]*,(?:BINARY_DIR|SOURCE_DIR)>"
    r"|\$<TARGET_(?:FILE|LINKER_FILE|OBJECTS|PROPERTY:[^>]*,LOCATION)[^>]*>"
)
DEFINITION_CALLS = {
    "target_compile_definitions",
    "add_compile_definitions",
    "add_definitions",
}
DEFINITION_KEYWORDS = {"DEFINITIONS", "COMPILE_DEFINITIONS"}
KEYWORD = re.compile(r"^[A-Z][A-Z0-9_]*$")
CALL = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(")


@dataclass(frozen=True)
class Finding:
    path: Path
    line: int
    value: str


def _files(root: Path) -> Iterator[Path]:
    for directory, subdirs, names in os.walk(root):
        subdirs[:] = [d for d in subdirs if d not in SKIP and not d.startswith(".")]
        for name in names:
            if name == "CMakeLists.txt" or name.endswith(".cmake"):
                yield (Path(directory) / name).relative_to(root)


def _strip_comments(text: str) -> str:
    """The text with each `#` comment blanked (a `#` inside a quoted argument is kept), line breaks kept."""
    out = []
    for line in text.splitlines(keepends=True):
        quoted = False
        for index, char in enumerate(line):
            if char == '"' and (index == 0 or line[index - 1] != "\\"):
                quoted = not quoted
            elif char == "#" and not quoted:
                line = line[:index] + ("\n" if line.endswith("\n") else "")
                break
        out.append(line)
    return "".join(out)


def _calls(text: str) -> Iterator[tuple[str, int, list[tuple[str, int]]]]:
    """Each call's name, line and arguments (each with its line), for calls whose parentheses balance."""
    for match in CALL.finditer(text):
        depth = 0
        start = match.end()
        index = start
        while index < len(text):
            char = text[index]
            if char == "(":
                depth += 1
            elif char == ")":
                if depth == 0:
                    break
                depth -= 1
            index += 1
        else:
            continue
        body = text[start:index]
        line = text.count("\n", 0, match.start()) + 1
        arguments = []
        for argument in re.finditer(
            r'"(?:[^"\\]|\\.)*"|[^\s"]+(?:"(?:[^"\\]|\\.)*")?[^\s"]*', body
        ):
            arguments.append(
                (argument.group(0), line + body.count("\n", 0, argument.start()))
            )
        yield match.group(1), line, arguments


def _definitions(
    name: str, arguments: list[tuple[str, int]]
) -> Iterator[tuple[str, int]]:
    if name.lower() in DEFINITION_CALLS:
        yield from arguments
        return
    inside = False
    for value, line in arguments:
        if value in DEFINITION_KEYWORDS:
            inside = True
        elif KEYWORD.match(value):
            inside = False
        elif inside:
            yield value, line


def findings(root: Path = REPO) -> list[Finding]:
    """Every compile definition under `root` whose value names a checkout or build directory."""
    found = []
    for rel in sorted(_files(root)):
        text = _strip_comments((root / rel).read_text(errors="replace"))
        for name, _, arguments in _calls(text):
            for value, line in _definitions(name, arguments):
                if PATH_VALUE.search(value):
                    found.append(Finding(rel, line, value))
    return found


def main() -> int:
    found = findings()
    for finding in found:
        print(
            f"{finding.path}:{finding.line}: compile definition names a checkout or build directory: {finding.value}\n"
            "    put the path in the tree's generated test paths (tests/support/cmake/test_paths.cmake)"
        )
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
