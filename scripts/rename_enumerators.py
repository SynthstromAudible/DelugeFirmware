#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Rename an enum's enumerators by the compiler's errors.

A name like `Kind::SLOT` belongs to dozens of enums, so a text substitution cannot tell its callers apart; the
compiler can. Rename the enumerators in the enum's definition by hand, then run this: it builds each CMake tree
(`cmake --build DIR [--config CONFIG] -- -k 0`), takes every
`no member named '<OLD>' in '<enum>'` error for the enum and the names in the map, replaces the name at the error's
line and column (a relative path is read from the tree's directory, where ninja runs the compiler), and builds again,
until every tree builds or a round finds nothing to fix.

It edits only a place whose text is the name it replaces, and reads every file of a round before it writes any, so a refusal
leaves the tree untouched. A `use of undeclared identifier` (a caller behind `using enum`) is printed for a hand fix.

Usage:
    scripts/rename_enumerators.py --enum deluge::plugin::Status --map CONTINUE=Continue --map TAIL=Tail \\
        --tree build:Release --tree build/test-host:Debug --tree build/test-arm
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
NO_MEMBER = re.compile(
    r"^(?P<file>[^:\n]+):(?P<line>\d+):(?P<column>\d+): error: no member named '(?P<old>\w+)' in '(?P<enum>[\w:]+)'",
    re.MULTILINE,
)
QUALIFIER = re.compile(rb"(?:\w+::)+")
COLOUR = re.compile(
    r"\x1b\[[0-9;]*m"
)  # a tree built with CMAKE_COLOR_DIAGNOSTICS colours its errors
ERROR = re.compile(r"^[^:\n]+:\d+:\d+: error: .*$", re.MULTILINE)


@dataclass(frozen=True)
class Fix:
    file: str
    line: int
    column: int
    old: str
    new: str


def fixes(
    build_output: str, enum: str, mapping: dict[str, str], base: str = ""
) -> list[Fix]:
    """Each place @p build_output says lacks one of @p mapping's old names in @p enum, once; a relative path is read
    from @p base, the directory the compiler ran in."""
    found: dict[Fix, None] = {}
    for m in NO_MEMBER.finditer(COLOUR.sub("", build_output)):
        if m.group("enum") == enum and m.group("old") in mapping:
            old = m.group("old")
            found[
                Fix(
                    os.path.normpath(os.path.join(base, m.group("file"))),
                    int(m.group("line")),
                    int(m.group("column")),
                    old,
                    mapping[old],
                )
            ] = None
    return list(found)


def apply(fixes: list[Fix], repo: Path) -> list[str]:
    """Make @p fixes (paths relative to @p repo, or absolute); the problems, with nothing written, if any refuses."""
    by_file: dict[Path, dict[tuple[int, int, str, str], Fix]] = {}
    for fix in fixes:
        path = Path(os.path.realpath(repo / fix.file))
        by_file.setdefault(path, {})[(fix.line, fix.column, fix.old, fix.new)] = fix
    problems: list[str] = []
    rewritten: dict[Path, bytes] = {}
    for path, file_fixes in by_file.items():
        if not path.is_file():
            problems.append(f"{path}: no such file")
            continue
        # clang's columns count bytes, so the line is edited as UTF-8 bytes.
        lines = path.read_bytes().splitlines(keepends=True)
        # Resolve each fix to the name's own column on the unedited line, then make each place's edit once.
        places: dict[tuple[int, int], Fix] = {}
        for fix in file_fixes.values():
            start, old = fix.column - 1, fix.old.encode()
            text = lines[fix.line - 1] if fix.line <= len(lines) else b""
            # Typo correction (`; did you mean 'other::NAME'?`) points at the qualifier: follow it to the name.
            if qualified := QUALIFIER.match(text, start):
                start = qualified.end()
            end = start + len(old)
            if (
                text[start:end] != old
                or re.match(rb"\w", text[end : end + 1])
                or (start > 0 and re.match(rb"\w", text[start - 1 : start]))
            ):
                problems.append(
                    f"{fix.file}:{fix.line}:{fix.column}: the name there is not {fix.old}"
                )
                continue
            places[(fix.line, start)] = fix
        for (line, start), fix in sorted(
            places.items(), key=lambda p: (p[0][0], -p[0][1])
        ):
            text = lines[line - 1]
            lines[line - 1] = (
                text[:start] + fix.new.encode() + text[start + len(fix.old.encode()) :]
            )
        rewritten[path] = b"".join(lines)
    if problems:
        return problems
    for path, text in rewritten.items():
        path.write_bytes(text)
    return []


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--enum", required=True, help="the enum's qualified name, as clang prints it"
    )
    parser.add_argument("--map", action="append", required=True, metavar="OLD=New")
    parser.add_argument(
        "--tree", action="append", required=True, metavar="DIR[:CONFIG]"
    )
    args = parser.parse_args(argv)
    if bad := [pair for pair in args.map if "=" not in pair]:
        parser.error(f"--map takes OLD=New, not {', '.join(bad)}")
    mapping = dict(pair.split("=", 1) for pair in args.map)

    while True:
        outputs, found, failed = [], {}, False
        for tree in args.tree:
            directory, _, config = tree.partition(":")
            command = ["cmake", "--build", directory]
            command += ["--config", config] if config else []
            result = subprocess.run(
                [*command, "--", "-k", "0"],
                cwd=REPO,
                capture_output=True,
                text=True,
                check=False,
            )
            out = COLOUR.sub("", result.stdout + result.stderr)
            outputs.append(out)
            found.update(dict.fromkeys(fixes(out, args.enum, mapping, base=directory)))
            failed |= result.returncode != 0
        if not failed:
            print("every tree builds")
            return 0
        output = "\n".join(outputs)
        round_fixes = list(found)
        if not round_fixes:
            print("\n".join(dict.fromkeys(ERROR.findall(output))))
            print(
                "rename_enumerators: the builds fail with nothing left to fix",
                file=sys.stderr,
            )
            return 1
        problems = apply(round_fixes, REPO)
        if problems:
            print("\n".join(problems))
            print(
                "rename_enumerators: refused; nothing written this round",
                file=sys.stderr,
            )
            return 1
        print(f"fixed {len(round_fixes)} place(s); building again")


if __name__ == "__main__":
    sys.exit(main())
