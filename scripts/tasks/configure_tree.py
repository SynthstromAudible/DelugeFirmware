# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Configures a CMake tree holding its build lock, clearing it first when it cannot be reused.

A configure is a build: it rewrites the tree's build files and link closures, and a tree configured from another source
or with another compiler must be cleared, archives and all. So it waits for the tree's readers and builders and keeps
them off until it is done. The check runs again under the lock (another run may have configured the tree since this
one was planned), and the clear keeps the lock file, so the lock every holder took stays the one the next opens.

Usage: configure_tree.py <tree> <source> [--cxx CXX] -- <cmake command...>
"""

from __future__ import annotations

import argparse
import fcntl
import subprocess
import sys
from pathlib import Path

import test_builds as tb


def main(argv: list[str]) -> int:
    if "--" not in argv:
        print(
            "usage: configure_tree.py <tree> <source> [--cxx CXX] -- <cmake command...>",
            file=sys.stderr,
        )
        return 2
    split = argv.index("--")
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("tree", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("--cxx")
    args = parser.parse_args(argv[:split])
    command = argv[split + 1 :]
    if not command:
        parser.error("name the cmake command after --")
    args.tree.mkdir(parents=True, exist_ok=True)
    with (args.tree / tb.TREE_BUILD_LOCK).open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if not tb.needs_configure(args.tree, args.source, args.cxx):
            return 0
        tb.clear_tree(args.tree)
        return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
