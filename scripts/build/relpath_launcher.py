#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The local sccache mode's compiler launcher: one compile command, made independent of where the checkout is.

cmake/compile_cache.cmake sets it as the global RULE_LAUNCH_COMPILE when DELUGE_COMPILE_CACHE=sccache, so CMake runs
`python3 relpath_launcher.py sccache <compiler> <args>...` for every compile, its synthesized std module targets'
among them. It rewrites the command so two checkouts of one commit send sccache the same one, then runs sccache:

- an absolute path under the checkout root, alone or as the value of `-I`, `-isystem`, `-include`, `-iquote` or a
  `-opt=` / `--opt=`, becomes relative to the build directory (the working directory); a path outside the root (the
  system) stays as it is, and so does one under the root's toolchain/: every checkout compiles with the main
  checkout's toolchain by its absolute path (DBT_TOOLCHAIN_PATH), so it is the same in all of them;
- `-fmacro-prefix-map=<root>/=` is re-rooted to the relative root, so `__FILE__` still reads `src/...`;
- `-ffile-compilation-dir=.` is added, so debug info names the build directory relatively;
- `-Xclang -fmodule-file-home-is-cwd` goes to clang through CCC_OVERRIDE_OPTIONS (appended to any value already
  there): sccache refuses an `-Xclang` flag it does not know, and without it a module file records absolute paths;
- SCCACHE_CLIENT_SIDE=1 unless the environment says otherwise: sccache's server cannot cache a compile that reads a
  response file (CMake's module maps), its client can.

`-D` values are never rewritten (no definition names a path: scripts/check_flag_paths.py), nor are `@` response files
(CMake's module maps already name files relatively). A module scan (clang-scan-deps) runs as CMake wrote it, uncached.
Without sccache on the PATH the compiler runs as CMake wrote it, and the first compile of a build says so once.

The checkout root is the nearest ancestor of the build directory holding `.git` (a directory, or a worktree's file).
The launcher retires when CMake and sccache name module files and paths relatively themselves.
"""

from __future__ import annotations

import os
import shutil
import sys
from pathlib import Path

PREFIX_MAPS = ("-fmacro-prefix-map=", "-ffile-prefix-map=", "-fdebug-prefix-map=")
GLUED = ("-isystem", "-include", "-iquote", "-I")
MODULE_FILE_HOME = "+-Xclang +-fmodule-file-home-is-cwd"
WARNED = ".relpath_launcher_no_sccache"


def checkout_root(cwd: str) -> str | None:
    """The nearest ancestor of @p cwd (itself included) holding `.git`; None outside a checkout."""
    directory = Path(cwd)
    for candidate in (directory, *directory.parents):
        if (candidate / ".git").exists():
            return str(candidate)
    return None


def rewrite(args: list[str], cwd: str, root: str) -> list[str]:
    """@p args (the compiler and its arguments) with the checkout's absolute paths made relative to @p cwd, plus
    `-ffile-compilation-dir=.` after the compiler."""
    prefix = root.rstrip("/") + "/"
    shared = prefix + "toolchain/"
    rel_root = os.path.relpath(root, cwd)

    def rel(path: str) -> str:
        if path.startswith(shared):
            return path
        if path == root.rstrip("/") or path.startswith(prefix):
            return os.path.relpath(os.path.normpath(path), cwd)
        return path

    def one(arg: str) -> str:
        if arg.startswith(("-D", "@")):
            return arg
        if arg.startswith("/"):
            return rel(arg)
        for option in PREFIX_MAPS:
            if arg.startswith(option):
                old, _, new = arg[len(option) :].partition("=")
                if old.rstrip("/") == root.rstrip("/"):
                    return f"{option}{rel_root}/={new}"
                return f"{option}{rel(old)}={new}"
        for option in GLUED:
            if arg.startswith(option + "/"):
                return option + rel(arg[len(option) :])
        if arg.startswith("-") and "=/" in arg:
            key, _, value = arg.partition("=")
            return f"{key}={rel(value)}"
        return arg

    compiler, *rest = args
    return [compiler, "-ffile-compilation-dir=.", *(one(arg) for arg in rest)]


def is_scan(program: str) -> bool:
    return Path(program.strip('"')).name.startswith("clang-scan-deps")


def override_options(existing: str | None) -> str:
    """CCC_OVERRIDE_OPTIONS with the module-file flag appended; '#' (silent) when there was none."""
    return f"{existing or '#'} {MODULE_FILE_HOME}"


def warn_once(cwd: str) -> None:
    marker = Path(cwd) / WARNED
    if not marker.exists():
        marker.touch()
        print(
            "relpath_launcher: sccache is not on the PATH; compiling without a cache "
            "(DELUGE_COMPILE_CACHE=sccache, cmake/compile_cache.cmake)",
            file=sys.stderr,
        )


def plan(
    argv: list[str], cwd: str, environ: dict[str, str]
) -> tuple[list[str], dict[str, str]]:
    """The command to run for launcher arguments @p argv (`sccache <compiler> <args>...`) and its environment."""
    cache, *args = argv
    if not args:
        raise SystemExit(
            "relpath_launcher: usage: relpath_launcher.py sccache <compiler> <args>..."
        )
    if is_scan(args[0]):
        return [args[0].strip('"'), *args[1:]], environ
    if shutil.which(cache, path=environ.get("PATH")) is None:
        warn_once(cwd)
        return args, environ
    root = checkout_root(cwd)
    if root is None:
        return [cache, *args], environ
    env = dict(environ)
    env["CCC_OVERRIDE_OPTIONS"] = override_options(environ.get("CCC_OVERRIDE_OPTIONS"))
    env.setdefault("SCCACHE_CLIENT_SIDE", "1")
    return [cache, *rewrite(args, cwd, root)], env


def main() -> None:
    command, env = plan(sys.argv[1:], os.getcwd(), dict(os.environ))
    os.execvpe(command[0], command, env)


if __name__ == "__main__":
    main()
