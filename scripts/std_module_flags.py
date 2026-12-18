#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""`import std;` for a compile outside the CMake trees: builds std and std.compat the way cmake/deluge_std_module.cmake
builds them, for the very compiler and flags the caller compiles with, and prints the flags that use them.

Usage: std_module_flags.py [--cache DIR] -- COMPILER [FLAG ...]

A module's compiled interface (BMI) loads only into a compile with its own target and language options, so the FLAGs
are the compile's own (its -std=, target, sanitizers, -O level; no sources or outputs). Printed, one per line: the fixed
library headers (`-isystem`, std_module_source.py's overlay), `-fmodule-file=` for both modules and the std prelude
(`-include`, std_prelude.py). The modules are kept under DIR (default build/std_module_cache in the checkout) by a hash
of the compiler and flags, so a second compile with the same ones reuses them; a lock keeps two builds of one apart.

A script compiling by hand reads them into its command:

    mapfile -t std < <(python3 scripts/std_module_flags.py -- "$CXX" "${flags[@]}")
    "$CXX" "${flags[@]}" "${std[@]}" main.cpp
"""

from __future__ import annotations

import argparse
import fcntl
import hashlib
import itertools
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def uses(directory: Path) -> list[str]:
    """The flags a compile adds to import the modules built in @p directory."""
    return [
        f"-isystem{directory / 'overlay'}",
        f"-fmodule-file=std={directory / 'std.pcm'}",
        f"-fmodule-file=std.compat={directory / 'std.compat.pcm'}",
        f"-include{directory / 'prelude.h'}",
    ]


def directory_for(cache: Path, compiler: str, flags: list[str]) -> Path:
    """Where the modules for @p compiler with @p flags are kept under @p cache."""
    digest = hashlib.sha256("\0".join([compiler, *flags]).encode()).hexdigest()[:16]
    return cache / f"std_module_{digest}"


def library_include(manifest: Path) -> Path:
    """The include directory of the library whose modules manifest is @p manifest: the parent of the directory its std
    source is in (`bits/std.cc`)."""
    modules = json.loads(manifest.read_text())["modules"]
    source = (manifest.parent / modules[0]["source-path"]).resolve()
    return source.parent.parent


def run(command: list[str]) -> str:
    """Runs @p command; raises with its output when it fails."""
    done = subprocess.run(command, capture_output=True, text=True, check=False)
    if done.returncode:
        raise RuntimeError(f"{' '.join(command)} failed:\n{done.stderr}")
    return done.stdout


# libstdc++'s per-multilib configuration headers: <prefix>/include/c++/<version>/<triple>/<multilib>.
MULTILIB_INCLUDE = re.compile(r"/include/c\+\+/[^/]+/[^/]+/(.+)$")


def multilib_manifest(flags: list[str]) -> Path | None:
    """The libstdc++ manifest of the multilib @p flags compile for, or None.

    A bare-metal clang searches only its sysroot's base multilib (<sysroot>/lib), so -print-file-name misses the
    manifest of the one the flags select; they name it in the libstdc++ configuration they include, and its manifest is
    <sysroot>/lib/<multilib>/libstdc++.modules.json."""
    sysroot = next(
        (f.removeprefix("--sysroot=") for f in flags if f.startswith("--sysroot=")),
        None,
    )
    includes = [b for a, b in itertools.pairwise(flags) if a == "-isystem"]
    includes += [
        f.removeprefix("-isystem")
        for f in flags
        if f.startswith("-isystem") and f != "-isystem"
    ]
    if sysroot is None:
        return None
    for include in includes:
        match = MULTILIB_INCLUDE.search(include)
        if match:
            manifest = Path(sysroot) / "lib" / match.group(1) / "libstdc++.modules.json"
            if manifest.is_file():
                return manifest
    return None


def build(directory: Path, compiler: str, flags: list[str]) -> None:
    """Builds std and std.compat for @p compiler with @p flags into @p directory, with the prelude."""
    manifest = multilib_manifest(flags) or Path(
        run([compiler, *flags, "-print-file-name=libstdc++.modules.json"]).strip()
    )
    if not manifest.is_absolute() or not manifest.is_file():
        raise RuntimeError(f"{compiler} finds no libstdc++.modules.json")
    sources, overlay = directory / "sources", directory / "overlay"
    run(
        [
            sys.executable,
            str(ROOT / "scripts/std_module_source.py"),
            str(manifest),
            str(sources),
            "--overlay",
            str(overlay),
        ]
    )
    include = library_include(manifest)
    # Its backward/ holds <strstream>, which clang's bare-metal driver does not search.
    module_flags = [
        *flags,
        "-w",
        "-Wno-reserved-module-identifier",
        f"-isystem{overlay}",
        f"-isystem{include / 'backward'}",
    ]
    deps = directory / "std.d"
    run(
        [
            compiler,
            *module_flags,
            "-M",
            "-MF",
            str(deps),
            "-x",
            "c++",
            str(sources / "std.cppm"),
        ]
    )
    run(
        [
            sys.executable,
            str(ROOT / "scripts/std_prelude.py"),
            str(deps),
            str(include),
            str(directory / "prelude.h"),
        ]
    )
    std_bmi = directory / "std.pcm"
    run(
        [
            compiler,
            *module_flags,
            "--precompile",
            str(sources / "std.cppm"),
            "-o",
            str(std_bmi),
        ]
    )
    run(
        [
            compiler,
            *module_flags,
            f"-fmodule-file=std={std_bmi}",
            "--precompile",
            str(sources / "std.compat.cppm"),
            "-o",
            str(directory / "std.compat.pcm"),
        ]
    )


def std_module(cache: Path, compiler: str, flags: list[str]) -> list[str]:
    """Builds std and std.compat for @p compiler with @p flags under @p cache, unless they are there already, and
    returns the flags that import them."""
    directory = directory_for(cache, compiler, flags)
    done = directory / "done"
    if not done.is_file():
        directory.mkdir(parents=True, exist_ok=True)
        with open(directory / "lock", "w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            if not done.is_file():
                build(directory, compiler, flags)
                done.write_text("")
    return uses(directory)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--cache", type=Path, default=ROOT / "build/std_module_cache")
    parser.add_argument("compiler")
    parser.add_argument("flags", nargs=argparse.REMAINDER)
    args = parser.parse_args(argv)
    flags = args.flags[1:] if args.flags[:1] == ["--"] else args.flags
    try:
        print("\n".join(std_module(args.cache.resolve(), args.compiler, flags)))
    except RuntimeError as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
