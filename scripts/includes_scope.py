# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The include gate's scope and build configs, read from scripts/includes.toml.

A file is judged under every build config that builds it: a source when the config's database compiles it (its own
entry, or the unity source that includes it), a header when it compiles standalone with the flags of its library's
entry, or else of the nearest source's in the same language. C files and the listed C headers are judged as C.
"""

from __future__ import annotations

import fnmatch
import functools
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
# A CMake unity source names each member by absolute path.
UNITY_MEMBER = re.compile(r'^#include "([^"]+)"', re.MULTILINE)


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
    ignore_headers: tuple[tuple[str, str | None], ...]
    configs: tuple[BuildConfig, ...]
    c_headers: tuple[str, ...] = ()
    include_roots: tuple[str, ...] = ()
    last: tuple[str, ...] = ()

    def ignore_headers_for(self, language: str) -> tuple[str, ...]:
        """The ignore regexes for a judgement as @p language ("c" or "c++"): those for every language and its own."""
        return tuple(
            regex for regex, only in self.ignore_headers if only in (None, language)
        )


def load(path: Path) -> IncludesConfig:
    data = tomllib.loads(path.read_text())
    return IncludesConfig(
        trees=tuple(data["trees"]),
        exclude=tuple(e["pattern"] for e in data.get("exclude", [])),
        facades=frozenset(f["header"] for f in data.get("facade", [])),
        ignore_headers=tuple(
            (i["regex"], i.get("language")) for i in data.get("ignore", [])
        ),
        configs=tuple(
            BuildConfig(
                name, c["database"], c["build_config"], tuple(c.get("configure", []))
            )
            for name, c in data["config"].items()
        ),
        c_headers=tuple(data.get("c_headers", [])),
        include_roots=tuple(data.get("include_roots", [])),
        last=tuple(data.get("last", [])),
    )


def is_header(rel_path: str) -> bool:
    return Path(rel_path).suffix in HEADER_SUFFIXES


def is_c(
    cfg: IncludesConfig,
    rel_path: str,
    includers: dict[str, set[str]] | None = None,
) -> bool:
    """Whether @p rel_path is judged as C: a .c file, a header the config lists as C, or a header whose including
    sources (through @p includers, a file to the files that include it directly) are all C."""
    if Path(rel_path).suffix == ".c" or any(
        fnmatch.fnmatchcase(rel_path, pattern) for pattern in cfg.c_headers
    ):
        return True
    if not is_header(rel_path) or not includers:
        return False
    sources: set[str] = set()
    seen = {rel_path}
    frontier = set(includers.get(rel_path, ()))
    while frontier:
        rel = frontier.pop()
        if rel in seen:
            continue
        seen.add(rel)
        if is_header(rel):
            frontier |= includers.get(rel, set())
        else:
            sources.add(rel)
    return bool(sources) and all(Path(rel).suffix == ".c" for rel in sources)


# The std prelude every C++ compile includes first (cmake/deluge_std_module.cmake).
PRELUDE = "std_module/prelude.h"


def for_language(flags: list[str], language: str) -> list[str]:
    """@p flags without what belongs to the other language: an entry of one language lends its flags to a header
    judged in the other. Its language standard goes, and for C, the C++ std prelude and the module flags (the entry's
    module map, the modules it loads or writes)."""
    kept: list[str] = []
    skip = False
    for i, flag in enumerate(flags):
        if skip:
            skip = False
            continue
        if flag.startswith("-std=") and ("++" in flag) != (language == "c++"):
            continue
        if language == "c":
            if (
                flag == "-include"
                and i + 1 < len(flags)
                and flags[i + 1].endswith(PRELUDE)
            ):
                skip = True
                continue
            if (
                flag.startswith("-include") and flag.endswith(PRELUDE)
            ) or flag.startswith(("@", "-fmodule-file=", "-fmodule-output")):
                continue
        kept.append(flag)
    return kept


def _entry_is_c(entry: dict) -> bool:
    return Path(entry["file"]).suffix == ".c"


def in_scope(cfg: IncludesConfig, repo: Path, rel_path: str) -> bool:
    """Whether @p rel_path is a C or C++ file of a listed tree, outside vendor code, a crate's C ABI headers or build
    output, and every exclude pattern, and not a wrapper: a source that includes another source compiles it under its
    own defines, and the included source is the one judged."""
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
    if any(
        part in CRATE_SEGMENTS and (repo.joinpath(*parts[:i]) / "Cargo.toml").is_file()
        for i, part in enumerate(parts[:-1])
        if i >= 1
    ):
        return False
    return not (path.suffix in SOURCE_SUFFIXES and _includes_a_source(repo / rel_path))


INCLUDED_SOURCE = re.compile(
    r'^\s*#\s*include\s*"[^"]+\.(?:'
    + "|".join(s.lstrip(".") for s in sorted(SOURCE_SUFFIXES))
    + r')"',
    re.MULTILINE,
)


def _includes_a_source(path: Path) -> bool:
    try:
        return INCLUDED_SOURCE.search(path.read_text(errors="replace")) is not None
    except OSError:
        return False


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


@functools.cache
def _real(directory: str, file: str) -> str:
    return os.path.realpath(os.path.join(directory, file))


def _absolute(entry: dict) -> str:
    return _real(entry["directory"], entry["file"])


def _library_entry(
    entries: list[dict], layers: check_layers.Config, rel_path: str, c: bool
) -> dict | None:
    library = check_layers.owner(layers, rel_path)
    if library is None:
        return None
    fragment = "/" + library.root.removeprefix("src/").rstrip("/") + "/"
    return next(
        (
            e
            for e in entries
            if (fragment in e["file"] or fragment in e.get("output", ""))
            and _entry_is_c(e) == c
        ),
        None,
    )


@functools.cache
def _unity_file_members(path: str, mtime_ns: int) -> tuple[str, ...]:
    """The real paths of the sources unity file @p path (as of @p mtime_ns) includes."""
    text = Path(path).read_text()
    return tuple(os.path.realpath(m) for m in UNITY_MEMBER.findall(text))


def _unity_members(entries: list[dict]) -> dict[str, dict]:
    """Each unity-built source of @p entries, by real path, mapped to the unity entry that includes it. Each unity
    file is read once while it is unchanged."""
    members: dict[str, dict] = {}
    for e in entries:
        if "/Unity/unity_" not in e["file"]:
            continue
        path = _absolute(e)
        try:
            mtime = os.stat(path).st_mtime_ns
        except OSError:
            continue
        for member in _unity_file_members(path, mtime):
            members.setdefault(member, e)
    return members


def source_entry(
    entries: list[dict], layers: check_layers.Config, repo: Path, rel_path: str
) -> dict | None:
    """The entry that compiles source @p rel_path in this config, or None when the config does not build it."""
    absolute = os.path.realpath(repo / rel_path)
    own = next((e for e in entries if _absolute(e) == absolute), None)
    return own or _unity_members(entries).get(absolute)


def header_entry(
    entries: list[dict],
    layers: check_layers.Config,
    repo: Path,
    rel_path: str,
    c: bool = False,
    includers: dict[str, set[str]] | None = None,
) -> dict | None:
    """The entry whose flags header @p rel_path is compiled standalone with, or None when this config does not use it.

    A header something in scope includes takes the entry of the nearest source, through @p includers (a file to the
    files that include it directly), that this config builds; when this config builds none of them, it does not judge
    the header. A header nothing includes takes its library's entry in its language, else the source in its language
    sharing the longest directory prefix with it.
    """
    if includers and includers.get(rel_path):
        seen = {rel_path}
        frontier = sorted(includers[rel_path])
        while frontier:
            following: list[str] = []
            for rel in frontier:
                if rel in seen:
                    continue
                seen.add(rel)
                if not is_header(rel):
                    found = source_entry(entries, layers, repo, rel)
                    if found is not None:
                        return found
                following.extend(sorted(includers.get(rel, ())))
            frontier = following
        return None
    library = _library_entry(entries, layers, rel_path, c)
    if library is not None:
        return library
    target = Path(os.path.realpath(repo / rel_path)).parent.parts
    same = [e for e in entries if _entry_is_c(e) == c] or entries

    def shared(e: dict) -> int:
        n = 0
        for a, b in zip(Path(_absolute(e)).parent.parts, target):
            if a != b:
                break
            n += 1
        return n

    return max(same, key=shared)


# The config that judges the device build: its passes are the ones the clang-tidy and shape gates share.
DEVICE = "device"


def judging_entries(
    repo: Path,
    layers: check_layers.Config,
    cfg: IncludesConfig,
    entries: dict[str, list[dict]],
    rel_path: str,
    includers: dict[str, set[str]] | None = None,
) -> tuple[str, list[tuple[str, dict]], bool]:
    """@p rel_path's language, each config that judges it with the entry it is compiled with, and, for a header,
    whether any config uses it at all."""
    header = is_header(rel_path)
    c = is_c(cfg, rel_path, includers)
    judging: list[tuple[str, dict]] = []
    entered = False
    for build in cfg.configs:
        config_entries = entries.get(build.name) or []
        if not config_entries:
            continue
        if header:
            e = header_entry(
                config_entries, layers, repo, rel_path, c=c, includers=includers
            )
            if e is not None:
                entered = True
        else:
            e = source_entry(config_entries, layers, repo, rel_path)
        if e is not None:
            judging.append((build.name, e))
    return ("c" if c else "c++"), judging, entered
