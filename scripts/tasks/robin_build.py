# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""`dbt build --robin`: the firmware with its C++ built by Robin instead of CMake (docs/dev/robin.md)."""

from __future__ import annotations

import os
import shlex
import shutil
import subprocess
import sys
from collections.abc import Mapping, Sequence
from pathlib import Path

ENV = "DELUGE_ROBIN"
REPOSITORY = "https://github.com/FirestormAudio/robin-build"

# Robin's build for each CMake configuration that it makes an image of.
BUILDS = {"Release": "firmware", "RelWithDebInfo": "firmware-dev"}


def how_to_install(root: Path) -> str:
    version = (root / "robin/VERSION").read_text().strip()
    return (
        "To install the version this checkout needs:\n"
        f"  cargo install --locked --git {REPOSITORY} --rev {version}"
    )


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
    raise SystemExit(
        f"Robin is not on PATH or in ~/.cargo/bin, and {ENV} does not name it. {how_to_install(root)}"
    )


def build(
    root: Path,
    config: str,
    cargo_extra: Sequence[str],
    verbose: bool,
    env: Mapping[str, str] | None = None,
) -> int:
    """Has Robin make the product `image` (robin.toml), which compiles the C++, links it with the Rust half and checks
    the image (robin/image.py). It is left in .robin/out/<build>/. CMake's build/ stays as it is."""
    env = os.environ if env is None else env
    name = BUILDS[config]
    loud = ["--verbose"] if verbose else []
    cargo = [env.get("DELUGE_CARGO_ARGS", ""), shlex.join([*loud, *cargo_extra])]
    done = subprocess.run(
        [program(root, env), "build", f"{name}:image", *loud],
        cwd=root,
        env={**env, "DELUGE_CARGO_ARGS": " ".join(filter(None, cargo))},
        check=False,
    )
    if done.returncode == 0:
        print(f".robin/out/{name}/deluge.uf2 is ready, with its .elf and .hex")
    elif done.returncode == 2:
        # What Robin says of a robin.toml it cannot read, which an older one may not know all of.
        print(f"Is this Robin too old? {how_to_install(root)}", file=sys.stderr)
    return done.returncode
