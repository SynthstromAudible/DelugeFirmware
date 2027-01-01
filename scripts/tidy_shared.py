# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""How the clang-tidy, shape and includes gates compile a device file, so the three read one clang-tidy pass.

tidy_scope.shared_pass() keeps a pass per command; the gates share it only when they ask with the same command. The
include gate's device config picks the most exact entry (a library source's own unity batch, a header's nearest
includer's), and shared_inputs() gives the other two gates that same entry, language and flags.
"""

from __future__ import annotations

import functools
from dataclasses import dataclass
from pathlib import Path

import check_layers
import includes_reach
import includes_scope
from tidy_scope import (
    build_modules,
    compile_args,
    entry_for,
    flags_for,
    staged_tree,
)


@dataclass(frozen=True)
class SharedInputs:
    """What a gate compiles a file with for the shared pass."""

    directory: str
    flags: list[str]
    language: str
    ignore_headers: tuple[str, ...]
    entry: dict


@functools.cache
def _config(repo: Path) -> includes_scope.IncludesConfig:
    return includes_scope.load(repo / "scripts" / "includes.toml")


@functools.cache
def _graph(repo: Path, layers: check_layers.Config) -> dict[str, set[str]]:
    cfg = _config(repo)
    return includes_reach.kept_includers(
        repo,
        layers,
        includes_scope.scope_files(cfg, repo),
        cfg.include_roots,
        staged_tree(),
    )


# The last database the device config's entries were picked from, and those entries: a gate asks for every file it
# judges from one database.
_PICKED: tuple[list[dict], list[dict]] | None = None


def _device_entries(
    cfg: includes_scope.IncludesConfig, database: list[dict]
) -> list[dict]:
    global _PICKED
    picked = _PICKED
    if picked is None or picked[0] is not database:
        device = next(b for b in cfg.configs if b.name == includes_scope.DEVICE)
        picked = (database, includes_scope.entries_under(database, device.build_config))
        _PICKED = picked
    return picked[1]


def _judging(
    repo: Path,
    layers: check_layers.Config,
    database: list[dict],
    rel_path: str,
    cfg: includes_scope.IncludesConfig,
    graph: dict[str, set[str]] | None,
) -> tuple[str, dict | None]:
    """@p rel_path's language, and the entry the include gate's device config compiles it with, or None."""
    if graph is None:
        graph = _graph(repo, layers)
    entries = {includes_scope.DEVICE: _device_entries(cfg, database)}
    language, judging, _ = includes_scope.judging_entries(
        repo, layers, cfg, entries, rel_path, graph
    )
    return language, next(
        (e for name, e in judging if name == includes_scope.DEVICE), None
    )


def build_shared_modules(
    repo: Path, layers: check_layers.Config, database: list[dict], files: list[str]
) -> str | None:
    """Build the modules @p files import, before any is judged and before their flags are read (shared_inputs()): a
    borrowed entry's flags name the modules already built. Every interface is built only when a file borrows its entry
    (flags_for()). None, or why the build failed."""
    cfg = _config(repo)
    entries: list[dict] = []
    borrowing = False
    for rel_path in files:
        _, entry = _judging(repo, layers, database, rel_path, cfg, None)
        if entry is None:
            borrowing = True
            entry = entry_for(database, layers, rel_path)
        entries.append(entry)
    return build_modules(entries, borrowing=borrowing)


def shared_inputs(
    repo: Path,
    layers: check_layers.Config,
    database: list[dict],
    rel_path: str,
    cfg: includes_scope.IncludesConfig | None = None,
    graph: dict[str, set[str]] | None = None,
) -> SharedInputs:
    """How @p rel_path is compiled for the shared pass, from @p database (the device build's): as the include gate's
    device config compiles it (includes_scope.judging_entries()), else, for a file that config does not build, with
    the entry tidy_scope.flags_for() borrows, as C++."""
    cfg = cfg or _config(repo)
    language, entry = _judging(repo, layers, database, rel_path, cfg, graph)
    if entry is not None:
        flags = includes_scope.for_language(compile_args(entry), language)
        return SharedInputs(
            entry["directory"], flags, language, cfg.ignore_headers_for(language), entry
        )
    directory, flags = flags_for(database, layers, rel_path)
    return SharedInputs(
        directory,
        flags,
        "c++",
        cfg.ignore_headers_for("c++"),
        entry_for(database, layers, rel_path),
    )
