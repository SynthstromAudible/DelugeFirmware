# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Swap each include of a header that became a module for that module's import.

A header became a module when it is gone and the `.cppm` beside where it was declares `export module NAME;`. Each
top-level include of one is dropped, and its `import NAME;` joins the file's imports, sorted and without repeats: in a module
unit, after its module declaration and the imports that follow it (an import may not sit in the global module
fragment); elsewhere after the file's last top-level `#include` or `import` (a header included after an import whose
global fragment holds it meets clang's redefinition errors). A global module fragment left empty goes. An include under
`#if` is refused, printed and left for a hand edit.

Usage:
    python3 scripts/codemods/header_imports.py [--src src] FILE...
"""

from __future__ import annotations

import argparse
import re
import sys
from collections.abc import Callable
from pathlib import Path

INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)\.h"')
ANY_INCLUDE = re.compile(r"^\s*#\s*include\b")
IMPORT = re.compile(r"^\s*(?:export\s+)?import\s+([\w.:]+)\s*;")
CONDITIONAL_OPEN = re.compile(r"^\s*#\s*if")
CONDITIONAL_CLOSE = re.compile(r"^\s*#\s*endif\b")
MODULE_DECLARATION = re.compile(r"^\s*(?:export\s+)?module\s+[\w.]+(?::[\w.]+)?\s*;")
EXPORT_MODULE = re.compile(r"^\s*export\s+module\s+([\w.]+)\s*;", re.MULTILINE)


def module_of(src: Path, header: str) -> str | None:
    """The module `src/<header>.h` became, or None while the header exists or no interface declares one."""
    if (src / f"{header}.h").exists():
        return None
    interface = src / f"{header}.cppm"
    if not interface.exists():
        return None
    match = EXPORT_MODULE.search(interface.read_text(encoding="utf-8"))
    return match.group(1) if match else None


def rewrite(text: str, resolve: Callable[[str], str | None]) -> tuple[str, list[str]]:
    """@p text with its converted includes swapped for imports, and the lines it refused."""
    lines = text.split("\n")
    present = {m.group(1) for line in lines if (m := IMPORT.match(line))}
    out: list[str] = []
    wanted: list[str] = []
    refused: list[str] = []
    depth = 0
    anchor = -1
    declaration = -1
    first_removed = -1
    for line in lines:
        if CONDITIONAL_OPEN.match(line):
            depth += 1
        elif CONDITIONAL_CLOSE.match(line):
            depth -= 1
        match = INCLUDE.match(line)
        module = resolve(match.group(1)) if match else None
        if module is not None:
            if depth > 0:
                refused.append(line.strip())
                out.append(line)
                continue
            if first_removed < 0:
                first_removed = len(out)
            if module not in present and module not in wanted:
                wanted.append(module)
            continue
        out.append(line)
        if depth != 0:
            continue
        if MODULE_DECLARATION.match(line):
            declaration = len(out) - 1
            anchor = declaration
        elif IMPORT.match(line) or (declaration < 0 and ANY_INCLUDE.match(line)):
            anchor = len(out) - 1
    if first_removed < 0:
        return text, refused
    if not wanted:
        return "\n".join(drop_empty_fragment(out)), refused
    block = [f"import {name};" for name in sorted(wanted)]
    at = anchor + 1 if anchor >= 0 else first_removed
    return "\n".join(drop_empty_fragment(out[:at] + block + out[at:])), refused


def drop_empty_fragment(lines: list[str]) -> list[str]:
    """@p lines without a global module fragment (`module;`) that holds nothing but blank lines."""
    for i, line in enumerate(lines):
        if line.strip() == "module;":
            j = i + 1
            while j < len(lines) and lines[j].strip() == "":
                j += 1
            if j < len(lines) and MODULE_DECLARATION.match(lines[j]):
                return lines[:i] + lines[j:]
            return lines
    return lines


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--src", default="src", type=Path)
    parser.add_argument("files", nargs="+", type=Path)
    args = parser.parse_args()
    resolve = lambda header: module_of(args.src, header)
    any_refused = False
    for path in args.files:
        text = path.read_text(encoding="utf-8")
        out, refused = rewrite(text, resolve)
        if out != text:
            path.write_text(out, encoding="utf-8")
        for line in refused:
            any_refused = True
            print(f"{path}: refused: {line}")
    return 1 if any_refused else 0


if __name__ == "__main__":
    sys.exit(main())
