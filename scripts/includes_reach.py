# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The files a change can make fail the include gate: the changed files, and the files that include a changed header
directly or through a facade. A header that stops providing a symbol leaves its includers with an unused include and
a missing one without their own text changing."""

from __future__ import annotations

import fnmatch
import hashlib
import json
import os
import re
import subprocess
from pathlib import Path

import check_layers
from tidy_scope import HEADER_SUFFIXES, TIDY_CACHE

INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')


# Changes that can move the verdict on any file: the gate itself, its rules and ignore list, include resolution, and
# the build files that set flags and pin dependencies (CppSpec's, say).
EVERYTHING = (
    "scripts/check_includes.py",
    "scripts/includes_*.py",
    "scripts/includes.toml",
    "scripts/check_layers.py",
    "scripts/layers.toml",
    "scripts/tidy_scope.py",
    ".clangd",
    "*CMakeLists.txt",
    "*.cmake",
)


def changes_everything(changed: list[str]) -> bool:
    """Whether @p changed holds a change that can move the verdict on files it does not reach."""
    return any(
        fnmatch.fnmatchcase(f, pattern) for f in changed for pattern in EVERYTHING
    )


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


def _includes(path: Path) -> list[tuple[str, bool]]:
    """Each include of @p path: the name it gives, and whether it is written in angle brackets."""
    return [
        (match.group(2), match.group(1) == "<")
        for line in check_layers.read_lines(path)
        if (match := INCLUDE.match(line))
    ]


def _resolve(
    root: Path,
    layers: check_layers.Config,
    including: Path,
    name: str,
    angled: bool,
    extra: tuple[str, ...],
    by_suffix: dict[str, list[str]],
) -> Path | None:
    # An angled include is searched for only on the include paths: <string.h> beside a util/string.h is the C library's.
    if angled:
        for base in (*layers.tree.include_roots, *extra):
            candidate = root / base / name
            if candidate.is_file():
                return candidate.resolve()
        return None
    found = check_layers.resolve(root, layers, including, name)
    if found is not None:
        return found
    for base in extra:
        candidate = root / base / name
        if candidate.is_file():
            return candidate.resolve()
    # A test tree's own include roots: the one file of the scope the name is a path suffix of.
    matches = by_suffix.get(name.lstrip("./"), [])
    return (root / matches[0]).resolve() if len(matches) == 1 else None


def _suffix_index(scope: list[str]) -> dict[str, list[str]]:
    index: dict[str, list[str]] = {}
    for rel in scope:
        parts = rel.split("/")
        for i in range(len(parts)):
            index.setdefault("/".join(parts[i:]), []).append(rel)
    return index


def includers(
    repo: Path,
    layers: check_layers.Config,
    scope: list[str],
    extra_roots: tuple[str, ...] = (),
) -> dict[str, set[str]]:
    """Each file of ours that a file of @p scope includes, mapped to the files of @p scope that include it directly.
    A quoted include resolves as check_layers resolves one (beside the includer, then under each include root), then
    under @p extra_roots, then as the one file of @p scope it is a path suffix of; an angled one only under the include
    roots and @p extra_roots. One naming no file of ours (a standard header) adds nothing."""
    root = repo.resolve()
    by_suffix = _suffix_index(scope)
    found: dict[str, set[str]] = {}
    for rel in scope:
        path = root / rel
        for name, angled in _includes(path):
            resolved = _resolve(
                root, layers, path, name, angled, extra_roots, by_suffix
            )
            if resolved is not None and resolved.is_relative_to(root):
                found.setdefault(check_layers.relative(root, resolved), set()).add(rel)
    return found


def kept_includers(
    repo: Path,
    layers: check_layers.Config,
    scope: list[str],
    extra_roots: tuple[str, ...],
    tree: str | None,
    cache: Path = TIDY_CACHE,
) -> dict[str, set[str]]:
    """includers(), kept under @p cache for @p tree (tidy_scope.staged_tree()), so the three gates of one commit read
    the includes once. The key holds each scope file's identity on disk too, since an untracked file is in no tree.
    With no @p tree it is read every time."""
    if tree is None:
        return includers(repo, layers, scope, extra_roots)
    digest = hashlib.sha256(json.dumps([str(repo), extra_roots]).encode())
    for rel in scope:
        s = os.stat(repo / rel)
        digest.update(
            f"{rel}\0{s.st_ino} {s.st_size} {s.st_mtime_ns} {s.st_ctime_ns}\n".encode()
        )
    key = cache / tree / f"includers-{digest.hexdigest()}.json"
    if key.exists():
        return {rel: set(by) for rel, by in json.loads(key.read_text()).items()}
    found = includers(repo, layers, scope, extra_roots)
    key.parent.mkdir(parents=True, exist_ok=True)
    partial = key.with_suffix(f".{os.getpid()}")
    partial.write_text(json.dumps({rel: sorted(by) for rel, by in found.items()}))
    partial.replace(key)
    return found


def reach(
    repo: Path,
    layers: check_layers.Config,
    scope: list[str],
    changed: list[str],
    facades: frozenset[str],
    extra_roots: tuple[str, ...] = (),
) -> list[str]:
    """The files of @p scope that @p changed reaches, sorted."""
    graph = includers(repo, layers, scope, extra_roots)
    reached = {c for c in changed if c in set(scope)}
    queue = [c for c in changed if Path(c).suffix in HEADER_SUFFIXES]
    seen = set(queue)
    while queue:
        header = queue.pop()
        for rel in graph.get(header, ()):
            reached.add(rel)
            if rel in facades and rel not in seen:
                seen.add(rel)
                queue.append(rel)
    return sorted(reached)
