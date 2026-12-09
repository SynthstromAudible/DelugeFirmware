# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The commit and dirty flag a device image or the emulator is built from, handed to the identity crate.

`dbt build` and `dbt sim` call `identity_env` before cargo. It asks git, and writes the answer to
build/build_identity.txt only when it changed, so the identity crate's build script (which reruns when that file
changes) leaves the crate, and the device crate that depends on it, fresh when nothing changed. A plain `cargo build`
has no file, and the build script asks git itself.
"""

from __future__ import annotations

import subprocess
from pathlib import Path

IDENTITY_ENV = "DELUGE_BUILD_IDENTITY_FILE"
IDENTITY_FILE = "build_identity.txt"


def _git(root: Path, *args: str) -> str | None:
    try:
        result = subprocess.run(
            ["git", *args], cwd=root, capture_output=True, text=True, check=False
        )
    except OSError:
        return None
    return result.stdout if result.returncode == 0 else None


def read_identity(root: Path) -> tuple[str, bool]:
    """git's short commit at @p root and whether the work tree has changes; "unknown", clean outside a work tree.

    The same questions, and the same answers, as the identity crate's build script asks (src/identity.rs).
    """
    head = (_git(root, "rev-parse", "--short", "HEAD") or "").strip()
    if not head:
        return "unknown", False
    status = _git(root, "status", "--porcelain") or ""
    return head, bool(status.strip())


def write_identity(path: Path, identity: tuple[str, bool]) -> bool:
    """Writes @p identity to @p path (the commit, then 1 or 0) unless it already holds it; whether it wrote."""
    commit, dirty = identity
    text = f"{commit}\n{int(dirty)}\n"
    if path.is_file() and path.read_text() == text:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    return True


def identity_env(root: Path, build_dir: Path) -> dict[str, str]:
    """Writes the identity under @p build_dir if it changed, and returns the environment naming the file."""
    path = build_dir / IDENTITY_FILE
    write_identity(path, read_identity(root))
    return {IDENTITY_ENV: str(path)}
