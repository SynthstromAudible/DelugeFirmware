# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""`dbt build --robin`: the firmware with its C++ built by Robin instead of CMake (docs/dev/robin.md)."""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
from collections.abc import Mapping, Sequence
from pathlib import Path

ENV = "DELUGE_ROBIN"
REPOSITORY = "https://github.com/FirestormAudio/robin-build"

# Robin's build for each CMake configuration that it makes an image of.
BUILDS = {"Release": "firmware", "RelWithDebInfo": "firmware-dev"}


def program(root: Path, env: Mapping[str, str]) -> str:
    """The Robin to run: DELUGE_ROBIN's when that is set, else the one on PATH or where `cargo install` puts it, which
    not every shell has on PATH. Exits with a message without one."""
    named = env.get(ENV)
    home = env.get("HOME") or env.get("USERPROFILE") or ""
    installed = os.path.join(home, ".cargo", "bin")
    path = os.pathsep.join([env.get("PATH", ""), installed])
    found = shutil.which(named or "robin", path=path)
    if found:
        return found
    if named:
        raise SystemExit(f"{ENV} is set, but {named} is not an executable")
    version = (root / "robin/VERSION").read_text().strip()
    raise SystemExit(
        f"Robin is not on PATH or in ~/.cargo/bin, and {ENV} does not name it. "
        "To install the version this checkout needs:\n"
        f"  cargo install --locked --git {REPOSITORY} --rev {version}"
    )


def build(
    root: Path,
    config: str,
    cargo_extra: Sequence[str],
    verbose: bool,
    env: Mapping[str, str] | None = None,
) -> int:
    """Compiles the C++ with Robin, then links and checks the image with robin/image.py, which leaves it in
    .robin/out/<build>/. CMake's build/ stays as it is."""
    env = os.environ if env is None else env
    name = BUILDS[config]
    loud = ["--verbose"] if verbose else []
    compiled = subprocess.run(
        [program(root, env), "build", f"{name}:app", *loud],
        cwd=root,
        env=env,
        check=False,
    )
    if compiled.returncode:
        return compiled.returncode
    more = [*loud, *cargo_extra]
    link = [sys.executable, "robin/image.py", name, *(["--", *more] if more else [])]
    return subprocess.run(link, cwd=root, env=env, check=False).returncode
