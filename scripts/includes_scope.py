# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The include gate's scope and build configs, read from scripts/includes.toml.

A file is judged under every build config that builds it: a source when the config's database compiles it (its own
entry, or its unity-built library's), a header when it compiles standalone with the flags of its library's entry, or
else of the nearest source's.
"""

from __future__ import annotations

import fnmatch
import os
import re
from dataclasses import dataclass
from pathlib import Path

import check_layers
import tomllib
from tidy_scope import CRATE_SEGMENTS, HEADER_SUFFIXES, SOURCE_SUFFIXES

# Multi-config Ninja names each entry's config in a define: quoted and escaped in the command form, bare in the
# arguments form.
INTDIR = re.compile(r'-DCMAKE_INTDIR=\\?"?(\w+)')


@dataclass(frozen=True)
class BuildConfig:
    name: str
    database: str
    build_config: str
    configure: tuple[str, ...]


@dataclass(frozen=True)
class IncludesConfig:
    trees: tuple[str, ...]
    exclude: tuple[str, ...]
    facades: frozenset[str]
    ignore_headers: tuple[str, ...]
    configs: tuple[BuildConfig, ...]


def load(path: Path) -> IncludesConfig:
    data = tomllib.loads(path.read_text())
    return IncludesConfig(
        trees=tuple(data["trees"]),
        exclude=tuple(e["pattern"] for e in data.get("exclude", [])),
        facades=frozenset(f["header"] for f in data.get("facade", [])),
        ignore_headers=tuple(i["regex"] for i in data.get("ignore", [])),
        configs=tuple(
            BuildConfig(
                name, c["database"], c["build_config"], tuple(c.get("configure", []))
            )
            for name, c in data["config"].items()
        ),
    )


def is_header(rel_path: str) -> bool:
    return Path(rel_path).suffix in HEADER_SUFFIXES


def in_scope(cfg: IncludesConfig, repo: Path, rel_path: str) -> bool:
    """Whether @p rel_path is a C or C++ file of a listed tree, outside vendor code, a crate's C ABI headers or build
    output, and every exclude pattern."""
    path = Path(rel_path)
    if path.suffix not in SOURCE_SUFFIXES | HEADER_SUFFIXES:
        return False
    if not any(rel_path.startswith(tree) for tree in cfg.trees):
        return False
    if "third_party" in path.parts:
        return False
    if any(fnmatch.fnmatchcase(rel_path, pattern) for pattern in cfg.exclude):
        return False
    parts = path.parts
    return not any(
        part in CRATE_SEGMENTS and (repo.joinpath(*parts[:i]) / "Cargo.toml").is_file()
        for i, part in enumerate(parts[:-1])
        if i >= 1
    )


def scope_files(cfg: IncludesConfig, repo: Path) -> list[str]:
    """Every file in scope, repo-relative and sorted."""
    found: set[str] = set()
    for tree in cfg.trees:
        root = repo / tree
        if root.is_dir():
            found.update(
                p.relative_to(repo).as_posix() for p in root.rglob("*") if p.is_file()
            )
    return sorted(f for f in found if in_scope(cfg, repo, f))


def _config_of(entry: dict) -> str | None:
    text = entry.get("command") or " ".join(entry.get("arguments", []))
    match = INTDIR.search(text)
    return match.group(1) if match else None


def entries_under(database: list[dict], build_config: str) -> list[dict]:
    """@p database's entries compiled under @p build_config; all of them when the database names no config."""
    if all(_config_of(e) is None for e in database):
        return database
    return [e for e in database if _config_of(e) == build_config]


def _absolute(entry: dict) -> str:
    return os.path.realpath(os.path.join(entry["directory"], entry["file"]))


def _library_entry(
    entries: list[dict], layers: check_layers.Config, rel_path: str
) -> dict | None:
    library = check_layers.owner(layers, rel_path)
    if library is None:
        return None
    fragment = "/" + library.root.removeprefix("src/").rstrip("/") + "/"
    is_c = Path(rel_path).suffix == ".c"
    return next(
        (
            e
            for e in entries
            if (fragment in e["file"] or fragment in e.get("output", ""))
            and (Path(e["file"]).suffix == ".c") == is_c
        ),
        None,
    )


def source_entry(
    entries: list[dict], layers: check_layers.Config, repo: Path, rel_path: str
) -> dict | None:
    """The entry that compiles source @p rel_path in this config, or None when the config does not build it."""
    absolute = os.path.realpath(repo / rel_path)
    own = next((e for e in entries if _absolute(e) == absolute), None)
    return own or _library_entry(entries, layers, rel_path)


def header_entry(
    entries: list[dict], layers: check_layers.Config, repo: Path, rel_path: str
) -> dict:
    """The entry whose flags header @p rel_path is compiled standalone with: its library's, else the source sharing
    the longest directory prefix with it."""
    library = _library_entry(entries, layers, rel_path)
    if library is not None:
        return library
    target = Path(os.path.realpath(repo / rel_path)).parent.parts

    def shared(e: dict) -> int:
        n = 0
        for a, b in zip(Path(_absolute(e)).parent.parts, target):
            if a != b:
                break
            n += 1
        return n

    return max(entries, key=shared)
