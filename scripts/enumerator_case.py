# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The house enumerator check: one-word ALL-CAPS enumerators, which clang-tidy's CamelCase lets through.

clang-tidy's readability-identifier-naming spells CamelCase as `^[A-Z][a-zA-Z0-9]*$`, which `CONTINUE` and `POLY2`
match, and it has no option to refuse them. The house scheme spells enumerators CamelCase with acronyms as words
(`ButtonId::Midi`, `Layout::Lfo`), so an enumerator of two or more letters that are all capitals is wrong. A name with
an underscore (`FOO_BAR`) is already clang-tidy's finding and is not counted here. check_shape.py counts this check
per file in the shape baseline beside clang-tidy's.
"""

from __future__ import annotations

import re

ALL_CAPS_ENUMERATOR = "house-enumerator-case"
HOUSE_CHECKS: tuple[str, ...] = (ALL_CAPS_ENUMERATOR,)
# The house checks whose rows are recorded: --adopt refuses them for good, so a check paid down to no rows cannot be
# adopted again with new findings.
ADOPTED_CHECKS: frozenset[str] = frozenset({ALL_CAPS_ENUMERATOR})

_NUMBER = re.compile(r"\b\d[\w']*")
_LITERAL_OR_COMMENT = re.compile(
    r'(?:u8|u|U|L)?R"(?P<delim>[^()\\\s]{0,16})\(.*?\)(?P=delim)"'
    r'|//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\''
    r"|^[ \t]*#[^\n]*",
    re.DOTALL | re.MULTILINE,
)
_ENUM_HEAD = re.compile(
    r"\benum\b(?:\s+(?:class|struct)\b)?(?:\s*\[\[.*?\]\])*(?:\s+\w+)?(?:\s*:\s*[^{;]+?)?\s*([{;])"
)
_ATTRIBUTE = re.compile(r"\[\[.*?\]\]", re.DOTALL)
_IDENTIFIER = re.compile(r"[A-Za-z_]\w*")
_ALL_CAPS = re.compile(r"[A-Z][A-Z0-9]*")
_OPEN, _CLOSE = "([{", ")]}"


def _blank(match: re.Match[str]) -> str:
    """The match with every character but newlines turned to a space, so offsets keep their lines."""
    return re.sub(r"[^\n]", " ", match.group())


def _items(body: str, start: int) -> list[tuple[int, str]]:
    """The body's enumerator items split on its top-level commas, each with its offset in the text."""
    items, depth, angles, begin = [], 0, 0, 0
    for i, c in enumerate(body):
        if c in _OPEN:
            depth += 1
        elif c in _CLOSE:
            depth -= 1
        elif c == "<" and i > 0 and (body[i - 1].isalnum() or body[i - 1] == "_"):
            angles += 1  # a template argument list: `T<1, BIG>`, not `a < b`
        elif c == ">" and angles > 0:
            angles -= 1
        elif c == "," and depth == 0 and angles == 0:
            items.append((start + begin, body[begin:i]))
            begin = i + 1
    items.append((start + begin, body[begin:]))
    return items


def all_caps_enumerators(text: str) -> list[tuple[int, str]]:
    """Each one-word ALL-CAPS enumerator in @p text (C or C++ source), with its 1-based line."""
    code = _NUMBER.sub(
        lambda m: m.group().replace("'", " "), text
    )  # digit separators: 1'000
    code = _LITERAL_OR_COMMENT.sub(_blank, code)
    found = []
    for head in _ENUM_HEAD.finditer(code):
        if head.group(1) != "{":
            continue
        open_at, depth = head.end() - 1, 0
        for close_at in range(open_at, len(code)):
            depth += code[close_at] in "{"
            depth -= code[close_at] in "}"
            if depth == 0:
                break
        else:
            continue
        for offset, item in _items(code[open_at + 1 : close_at], open_at + 1):
            stripped = _ATTRIBUTE.sub(lambda m: " " * len(m.group()), item)
            name = _IDENTIFIER.search(stripped)
            if name is None:
                continue
            word = name.group()
            if _ALL_CAPS.fullmatch(word) and sum(c.isalpha() for c in word) >= 2:
                found.append((code.count("\n", 0, offset + name.start()) + 1, word))
    return found
