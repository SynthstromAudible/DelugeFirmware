# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The include gate's rules: how the build configs' judgements combine, and what a pragma must carry.

An include is removed only when every config that judged the file finds it unused, so one used under any #if branch
stays, and nothing is removed from a header a config enters but cannot compile standalone: that config's uses are
unknown. A missing include is inserted when any config misses it, but only when it resolves under every config that
enters the file; otherwise a human places it under a guard or keeps it with a pragma.
"""

from __future__ import annotations

import re
from collections.abc import Callable
from dataclasses import dataclass

from includes_engine import Insertion, Judgement, Removal

PRAGMA = re.compile(r"//\s*IWYU pragma:\s*(\w+)(.*)$")
REASON_TRIM = " \t-—–():,"


@dataclass(frozen=True)
class Outcome:
    """One file's edits across its judging configs: what to remove, what to insert (and which configs want each
    insertion), and what only a human can place."""

    remove: tuple[Removal, ...]
    insert: tuple[Insertion, ...]
    wanted_by: dict[str, tuple[str, ...]]
    hand: tuple[str, ...]


def combine(
    judged: dict[str, Judgement],
    resolves: Callable[[str, str], bool],
    unjudged: tuple[str, ...] = (),
) -> Outcome:
    """@p judged holds the verdicts of the configs that judged the file, @p unjudged names the configs that enter it but
    could not judge it; @p resolves(config, header) says whether a header resolves under a config."""
    if not judged:
        return Outcome((), (), {}, ())
    names = list(judged)
    by_line = [{r.line: r for r in judged[n].removals} for n in names]
    common = set(by_line[0]).intersection(*by_line[1:]) if not unjudged else set()
    remove = tuple(
        sorted((by_line[0][line] for line in common), key=lambda r: r.offset)
    )

    wanted: dict[str, tuple[Insertion, list[str]]] = {}
    for name in names:
        for insertion in judged[name].insertions:
            wanted.setdefault(insertion.header, (insertion, []))[1].append(name)
    insert: list[Insertion] = []
    wanted_by: dict[str, tuple[str, ...]] = {}
    hand: list[str] = []
    for header, (insertion, wanting) in sorted(wanted.items()):
        missing = [n for n in (*names, *unjudged) if not resolves(n, header)]
        if missing:
            hand.append(
                f"{header} is used under {', '.join(wanting)} but does not resolve under "
                f"{', '.join(missing)}: include it under a guard, or keep it with a pragma"
            )
            continue
        insert.append(insertion)
        wanted_by[header] = tuple(wanting)
    return Outcome(
        remove,
        tuple(sorted(insert, key=lambda i: (i.offset, i.header))),
        wanted_by,
        tuple(hand),
    )


def pragma_findings(
    rel_path: str, lines: list[str], facades: frozenset[str]
) -> list[str]:
    """Each pragma in @p lines that breaks the rules: only keep and export, each with a reason, exports only in a
    listed facade."""
    found: list[str] = []
    for number, line in enumerate(lines, 1):
        match = PRAGMA.search(line)
        if not match:
            continue
        kind, reason = match.group(1), match.group(2).strip(REASON_TRIM)
        where = f"{rel_path}:{number}"
        if kind not in ("keep", "export"):
            found.append(
                f"{where}: IWYU pragma: {kind} is not used here; use keep, or export from a listed facade"
            )
        elif not re.search(r"\w", reason):
            found.append(f"{where}: IWYU pragma: {kind} needs a reason after it")
        elif kind == "export" and rel_path not in facades:
            found.append(
                f"{where}: IWYU pragma: export outside a facade; list {rel_path} in scripts/includes.toml "
                "or include the header where it is used"
            )
    return found
