# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Builds the targets behind a configured tree's link closures, plus any targets named.

It reads each closure's targets (link_closure.targets), builds as wide as CMAKE_BUILD_PARALLEL_LEVEL says and holds the
tree's build lock, as every build of a test tree does. A test product plans this step before its tree is configured, so
the closure is read when the step runs, once it exists.

Usage: build_closure.py <tree> [--config C] [--closures NAME...] [--targets T...] [--held]
    --held: the caller holds the tree's build lock (configure_tree.py), so this takes none.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

import link_closure
import test_builds as tb


def command(
    tree: Path, closures: list[str], extra: list[str], config: str | None
) -> list[str]:
    """The `cmake --build` that builds @p closures' targets and @p extra in @p tree, each target once."""
    targets = [
        target for name in closures for target in link_closure.targets(tree, name)
    ] + extra
    argv = ["cmake", "--build", str(tree)]
    if config:
        argv += ["--config", config]
    level = os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL", "")
    if level.isdigit() and int(level) > 0:
        argv += ["--parallel", level]
    return [*argv, "--target", *dict.fromkeys(targets)]


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("tree", type=Path)
    parser.add_argument("--config")
    parser.add_argument("--closures", nargs="*", default=[])
    parser.add_argument("--targets", nargs="*", default=[])
    # The caller holds the tree's build lock already (configure_tree.py, building after its configure in one hold).
    parser.add_argument("--held", action="store_true")
    args = parser.parse_args(argv)
    if not args.closures and not args.targets:
        parser.error("name a closure or a target")
    if not (args.tree / "CMakeCache.txt").is_file():
        parser.error(f"{args.tree} is not a configured CMake tree: configure it first")
    # The tree's build lock, as every build of a test tree holds it (test_builds.tree_build; none without flock: macOS).
    lock = [] if args.held else tb.tree_build(args.tree, [])
    # A closure the tree's last configure did not write (one added since): configure it again, from its cache.
    if any(
        not (args.tree / "link_closure" / name / "targets.txt").is_file()
        for name in args.closures
    ):
        result = subprocess.run(
            [*lock, "cmake", str(args.tree)], check=False
        ).returncode
        if result != 0:
            return result
    built: list[str] = []
    failed: tuple[list[str], int] | None = None
    while True:
        argv = command(args.tree, args.closures, args.targets, args.config)
        targets = argv[argv.index("--target") + 1 :]
        if targets == built:
            return 0
        if failed is not None and targets == failed[0]:
            return failed[1]
        result = subprocess.run([*lock, *argv], check=False).returncode
        # A build that reconfigured the tree may have changed its closures: build again until they name nothing new.
        # That holds for a failed build too, which named a target the reconfigure dropped (a library renamed).
        if result != 0:
            failed = (targets, result)
        else:
            built = targets


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
