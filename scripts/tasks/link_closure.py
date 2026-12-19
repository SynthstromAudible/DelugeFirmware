# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Reads the link closures a CMake tree writes (cmake/deluge_link_closure.cmake): the static archives a named set of
roots reaches, and the targets that build them."""

from __future__ import annotations

from pathlib import Path


def _directory(tree: Path, name: str) -> Path:
    directory = tree / "link_closure" / name
    if not (directory / "targets.txt").is_file():
        raise FileNotFoundError(f"{directory} holds no closure: configure {tree} first")
    return directory


def targets(tree: Path, name: str) -> list[str]:
    """The targets closure @p name of @p tree builds: its roots, then the targets behind its archives."""
    text = (_directory(tree, name) / "targets.txt").read_text()
    return [line for line in text.splitlines() if line]


def archives(tree: Path, name: str, config: str | None = None) -> list[Path]:
    """The archives closure @p name of @p tree links, in link order: @p config's list in a multi-config tree, the one
    list otherwise."""
    directory = _directory(tree, name)
    path = directory / (f"{config}.txt" if config else "closure.txt")
    if not path.is_file():
        raise FileNotFoundError(
            f"{path} is missing: configure {tree} (a multi-config tree needs its config named)"
        )
    return [Path(line) for line in path.read_text().splitlines() if line]
