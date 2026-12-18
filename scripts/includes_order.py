# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The headers that must come last: those scripts/includes.toml lists under `last` (CppSpec, whose macros `context`,
`subject`, `it` and the rest rewrite any later header that uses those names) and every header of ours that includes one.

A file includes them after all its other includes, in two blocks of their own, which clang-format keeps apart: first
the bodies (the last headers that also bring headers of ours, which must be parsed before any CppSpec macro exists),
then the rest (CppSpec and the headers that bring only it).

Only the includes outside any conditional are ordered (an include guard does not count as one).
"""

from __future__ import annotations

import re
from collections.abc import Mapping
from dataclasses import dataclass

DIRECTIVE = re.compile(r"^\s*#\s*(\w+)\s*(.*)$")
INCLUDE = re.compile(r"""^\s*#\s*include\s*([<"])([^>"]+)[>"]""")
OURS = ("src/", "include/")

# The tiers an include sorts into.
OTHER, BODY, MACROS = 0, 1, 2


def _top_level_includes(text: str) -> list[tuple[int, str, str]]:
    """Each include outside a conditional, as (line index, the name as written with its delimiters, the bare name)."""
    lines = text.splitlines()
    directives = [
        (i, m)
        for i, m in ((i, DIRECTIVE.match(line)) for i, line in enumerate(lines))
        if m
    ]
    # An include guard: the first directive is `#ifndef X` and the next `#define X`.
    guard = None
    if (
        len(directives) >= 2
        and directives[0][1].group(1) == "ifndef"
        and directives[1][1].group(1) == "define"
        and directives[0][1].group(2).split()[:1]
        == directives[1][1].group(2).split()[:1]
    ):
        guard = directives[0][1].group(2).split()[0]
    depth = 0
    found = []
    for i, m in directives:
        word = m.group(1)
        if word in ("if", "ifdef", "ifndef"):
            if not (
                guard
                and word == "ifndef"
                and depth == 0
                and m.group(2).split()[:1] == [guard]
            ):
                depth += 1
        elif word == "endif":
            depth = max(depth - 1, 0)
        elif word == "include" and depth == 0:
            inc = INCLUDE.match(lines[i])
            if inc:
                close = ">" if inc.group(1) == "<" else '"'
                found.append((i, f"{inc.group(1)}{inc.group(2)}{close}", inc.group(2)))
    return found


@dataclass(frozen=True)
class Last:
    """The names that must come last, the headers of ours that bring one (`headers`), and which of those also bring
    headers of ours (`bodies`); `includers` maps a file to the files that include it directly."""

    names: tuple[str, ...]
    headers: frozenset[str]
    bodies: frozenset[str]
    includers: Mapping[str, set[str]]

    @staticmethod
    def of(
        names: tuple[str, ...],
        texts: Mapping[str, str],
        includers: Mapping[str, set[str]],
    ) -> Last:
        """The last headers among @p texts (each header of ours, by path, to its text)."""
        headers = {
            rel
            for rel, text in texts.items()
            if any(
                m and m.group(2) in names for m in map(INCLUDE.match, text.splitlines())
            )
        }
        queue = list(headers)
        while queue:
            header = queue.pop()
            for rel in includers.get(header, ()):
                if rel in texts and rel not in headers:
                    headers.add(rel)
                    queue.append(rel)
        includes: dict[str, set[str]] = {}
        for target, sources in includers.items():
            for source in sources:
                includes.setdefault(source, set()).add(target)
        bodies = {
            h
            for h in headers
            if any(t.startswith(OURS) and t not in headers for t in includes.get(h, ()))
        }
        changed = True
        while changed:
            changed = False
            for h in headers - bodies:
                if includes.get(h, set()) & bodies:
                    bodies.add(h)
                    changed = True
        return Last(names, frozenset(headers), frozenset(bodies), includers)

    def _header(self, rel_path: str, name: str) -> str | None:
        return next(
            (
                h
                for h in self.headers
                if (h == name or h.endswith("/" + name))
                and rel_path in self.includers.get(h, ())
            ),
            None,
        )

    def tier(self, rel_path: str, name: str) -> int:
        """Where @p name, included by @p rel_path, belongs."""
        if name in self.names:
            return MACROS
        header = self._header(rel_path, name)
        if header is None:
            return OTHER
        return BODY if header in self.bodies else MACROS

    def findings(self, rel_path: str, text: str) -> list[str]:
        """One finding when an include of @p rel_path comes after one that belongs in a later tier."""
        highest: tuple[int, str] | None = None
        for _, written, name in _top_level_includes(text):
            tier = self.tier(rel_path, name)
            if highest is not None and tier < highest[0]:
                return [
                    (
                        f"{rel_path}: {written} is included after {highest[1]}; CppSpec's macros must come last "
                        "(the headers that bring ours first); --fix moves them"
                    )
                ]
            if highest is None or tier > highest[0]:
                highest = (tier, written)
        return []

    def place(self, rel_path: str, text: str) -> str:
        """@p text with its bodies, then its other last includes, moved in their order to blocks after its final
        include."""
        if not self.findings(rel_path, text):
            return text
        includes = _top_level_includes(text)
        lines = text.splitlines(keepends=True)
        tiers = {i: self.tier(rel_path, name) for i, _, name in includes}
        moving = {i for i, t in tiers.items() if t != OTHER}
        final = max(i for i, _, _ in includes)

        def block(tier: int) -> list[str]:
            picked = [
                lines[i] if lines[i].endswith("\n") else lines[i] + "\n"
                for i in sorted(moving)
                if tiers[i] == tier
            ]
            return ["\n", *picked] if picked else []

        out: list[str] = []
        for i, line in enumerate(lines):
            if i not in moving:
                out.append(line)
            if i == final:
                out += block(BODY) + block(MACROS)
        # The moved includes can leave two blank lines in a row; they collapse to one.
        return re.sub(r"\n{3,}", "\n\n", "".join(out))
