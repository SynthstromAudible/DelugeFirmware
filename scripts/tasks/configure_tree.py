# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Configures a CMake tree holding its build lock, clearing it first when it cannot be reused, then builds it in the
same hold.

A configure is a build: it rewrites the tree's build files and link closures, and a tree configured from another source
or with another compiler must be cleared, archives and all. So it waits for the tree's readers and builders and keeps
them off until it is done, and until the build after it is done too: a reader let in between would find the tree
configured but not built. The check runs again under the lock (another run may have configured the tree since this
one was planned), and the clear keeps the lock file, so the lock every holder took stays the one the next opens.

Usage: configure_tree.py <tree> <source> [--cxx CXX] [--entry NAME=VALUE]... -- <cmake command...>
        [--then <build command...>]
    The build command runs whether or not the tree needed configuring, and takes no lock of its own (build_closure.py
    --held). CXX is the compiler the configure would take; a tree configured through a toolchain file is checked
    against the toolchain's instead (test_builds.tree_cxx), read from the cache under the lock. Each --entry is a cache
    entry the cmake command sets: a tree whose cache holds another value, or none, is configured again.
"""

from __future__ import annotations

import argparse
import fcntl
import os
import subprocess
import sys
from pathlib import Path

import test_builds as tb


def main(argv: list[str]) -> int:
    if "--" not in argv:
        print(
            "usage: configure_tree.py <tree> <source> [--cxx CXX] [--entry NAME=VALUE]... -- <cmake command...> "
            "[--then <build command...>]",
            file=sys.stderr,
        )
        return 2
    split = argv.index("--")
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("tree", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("--cxx")
    parser.add_argument("--entry", action="append", default=[])
    args = parser.parse_args(argv[:split])
    if bad := [e for e in args.entry if "=" not in e]:
        parser.error(f"--entry takes NAME=VALUE: {', '.join(bad)}")
    entries = dict(e.split("=", 1) for e in args.entry)
    command = argv[split + 1 :]
    build: list[str] = []
    if "--then" in command:
        then = command.index("--then")
        command, build = command[:then], command[then + 1 :]
    if not command:
        parser.error("name the cmake command after --")
    args.tree.mkdir(parents=True, exist_ok=True)
    with tb.holding(args.tree, fcntl.LOCK_EX):
        cxx = tb.tree_cxx(args.tree, args.cxx, os.environ)
        if tb.needs_configure(args.tree, args.source, cxx, entries):
            tb.clear_tree(args.tree)
            result = subprocess.run(command, check=False).returncode
            if result != 0:
                return result
        return subprocess.run(build, check=False).returncode if build else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
