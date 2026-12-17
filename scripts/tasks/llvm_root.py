# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Which LLVM tools the device build runs: DELUGE_LLVM_ROOT's install when that is set, else PATH's.

The Python half of cmake/deluge_llvm_tools.cmake: the cargo/lld link and the device shim must use the compiler that
built the C++ objects, so both halves resolve tools the same way.
"""

from __future__ import annotations

import os
import shutil
from collections.abc import Mapping
from pathlib import Path

ENV = "DELUGE_LLVM_ROOT"


def llvm_tool(name: str, env: Mapping[str, str] | None = None) -> str:
    """The absolute path of the LLVM tool `name`; exits with a message when it isn't there."""
    env = os.environ if env is None else env
    root = env.get(ENV)
    if root:
        path = Path(root) / "bin" / name
        if not (path.is_file() and os.access(path, os.X_OK)):
            raise SystemExit(f"{ENV} is set, but {path} is not an executable")
        return str(path)
    found = shutil.which(name, path=env.get("PATH"))
    if found is None:
        raise SystemExit(f"{name} not found on PATH (or set {ENV} to an LLVM install)")
    return found


def tree_compiler_mismatch(build_dir: str | Path, clangxx: str) -> str | None:
    """Why an existing build tree can't be reused with `clangxx`, or None when it can.

    CMake caches the compiler at first configure, so changing DELUGE_LLVM_ROOT later would leave the C++ objects on
    the old compiler while the link moves to the new one.
    """
    cache = Path(build_dir) / "CMakeCache.txt"
    if not cache.is_file():
        return None
    configured = next(
        (
            line.split("=", 1)[1]
            for line in cache.read_text().splitlines()
            if line.startswith("CMAKE_CXX_COMPILER:")
        ),
        None,
    )
    if configured is None or Path(configured).resolve() == Path(clangxx).resolve():
        return None
    return (
        f"{build_dir}/ was configured with {configured}, but this build would use {clangxx} "
        f"({ENV} {'set' if os.environ.get(ENV) else 'unset'}). One tree can't hold two compilers' "
        f"objects: run `rm -rf {build_dir}` and retry."
    )
