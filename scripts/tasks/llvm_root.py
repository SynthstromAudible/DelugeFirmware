# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Which LLVM tools the builds run: DELUGE_LLVM_ROOT's install when that is set, else the dbt toolchain's (device) or
clang from PATH (host).

The Python half of cmake/deluge_llvm_tools.cmake: the cargo/lld link and the device shim must use the compiler that
built the C++ objects, so both halves resolve tools the same way.
"""

from __future__ import annotations

import os
import subprocess
from collections.abc import Mapping
from pathlib import Path

ENV = "DELUGE_LLVM_ROOT"


def llvm_tool(
    name: str, toolchain_bin: Path, env: Mapping[str, str] | None = None
) -> str:
    """The absolute path of the LLVM tool `name`, from DELUGE_LLVM_ROOT's bin/ when that is set, else from
    `toolchain_bin` (the dbt toolchain's atfe/bin); exits with a message when it isn't there."""
    env = os.environ if env is None else env
    root = env.get(ENV)
    path = Path(root) / "bin" / name if root else Path(toolchain_bin) / name
    if os.name == "nt":
        path = path.with_name(f"{path.name}.exe")
    if not (path.is_file() and os.access(path, os.X_OK)):
        why = f"{ENV} is set, but " if root else ""
        raise SystemExit(f"{why}{path} is not an executable")
    return str(path)


def linker_thread_flags(clangxx: str) -> list[str]:
    """The flags of the device link for the threads of the lld beside `clangxx`.

    With several threads, toolchain v30's lld, 23.1.0, corrupts its own memory in some links of the firmware: it aborts,
    or keeps functions that nothing uses. So one before 24 gets one thread. That would hold for ThinLTO's backends too,
    which are not affected: 0 gives them their usual number again."""
    version = subprocess.run(
        [clangxx, "-dumpversion"], check=True, capture_output=True, text=True
    ).stdout
    if int(version.split(".")[0]) >= 24:
        return []
    return ["-Wl,--threads=1", "-Wl,--thinlto-jobs=0"]


def host_compilers(env: Mapping[str, str] | None = None) -> dict[str, str]:
    """The C and C++ compilers of the host builds (test trees, the host app, cargo's C++), as CC and CXX:
    DELUGE_LLVM_ROOT's clang and clang++ when that is set, so host and device build with one compiler and its
    compiler-rt, else clang and clang++ from PATH. The install must have clang-scan-deps too."""
    env = os.environ if env is None else env
    root = env.get(ENV)
    if not root:
        return {"CC": "clang", "CXX": "clang++"}
    bin_dir = Path(root) / "bin"
    # CMake's C++ module scan takes clang-scan-deps from beside the compiler, else from PATH: an install without one
    # would scan with another clang.
    llvm_tool("clang-scan-deps", bin_dir, env)
    return {
        "CC": llvm_tool("clang", bin_dir, env),
        "CXX": llvm_tool("clang++", bin_dir, env),
    }


def host_tool(name: str, env: Mapping[str, str] | None = None) -> str:
    """The LLVM tool `name` that goes with host_compilers(): DELUGE_LLVM_ROOT's when that is set, else `name` from PATH.
    llvm-profdata and llvm-cov must be the compiler's own version to read its coverage profiles."""
    env = os.environ if env is None else env
    root = env.get(ENV)
    return llvm_tool(name, Path(root) / "bin", env) if root else name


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
