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
from tidy_scope import compile_args, entry_for, flags_for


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
    return includes_reach.includers(
        repo, layers, includes_scope.scope_files(cfg, repo), cfg.include_roots
    )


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
    if graph is None:
        graph = _graph(repo, layers)
    device = next(b for b in cfg.configs if b.name == includes_scope.DEVICE)
    entries = includes_scope.entries_under(database, device.build_config)
    language, judging, _ = includes_scope.judging_entries(
        repo, layers, cfg, {includes_scope.DEVICE: entries}, rel_path, graph
    )
    entry = next((e for name, e in judging if name == includes_scope.DEVICE), None)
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
