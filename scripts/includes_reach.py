# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The files a change can make fail the include gate: the changed files, and the files that include a changed header
directly or through a facade. A header that stops providing a symbol leaves its includers with an unused include and
a missing one without their own text changing."""

from __future__ import annotations

import re
import subprocess
from pathlib import Path

import check_layers
from tidy_scope import HEADER_SUFFIXES

INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]')


def changed_files(repo: Path, ref: str) -> list[str]:
    """The files changed since @p ref's merge base with HEAD, and in the working tree."""

    def names(*args: str) -> set[str]:
        out = subprocess.run(
            ["git", "diff", "--name-only", "--diff-filter=ACMR", *args],
            cwd=repo,
            capture_output=True,
            text=True,
            check=True,
        ).stdout
        return {line for line in out.splitlines() if line}

    return sorted(names(f"{ref}...HEAD") | names("HEAD"))


def _includes(path: Path) -> list[str]:
    return [
        match.group(1)
        for line in check_layers.read_lines(path)
        if (match := INCLUDE.match(line))
    ]


def reach(
    repo: Path,
    layers: check_layers.Config,
    scope: list[str],
    changed: list[str],
    facades: frozenset[str],
) -> list[str]:
    """The files of @p scope that @p changed reaches, sorted. An include resolves as check_layers resolves a quoted
    one (beside the includer, then under each include root), whichever delimiters it is written with; one naming no
    file of ours (a standard header) adds nothing."""
    root = repo.resolve()
    in_scope = set(scope)
    includers: dict[str, set[str]] = {}
    for rel in scope:
        path = root / rel
        for name in _includes(path):
            resolved = check_layers.resolve(root, layers, path, name)
            if resolved is not None and resolved.is_relative_to(root):
                includers.setdefault(check_layers.relative(root, resolved), set()).add(
                    rel
                )

    reached = {c for c in changed if c in in_scope}
    queue = [c for c in changed if Path(c).suffix in HEADER_SUFFIXES]
    seen = set(queue)
    while queue:
        header = queue.pop()
        for rel in includers.get(header, ()):
            reached.add(rel)
            if rel in facades and rel not in seen:
                seen.add(rel)
                queue.append(rel)
    return sorted(reached)
