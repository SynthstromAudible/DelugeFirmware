# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Builds the targets behind a configured tree's link closures (link_closure.targets), plus any targets named, as wide
as CMAKE_BUILD_PARALLEL_LEVEL says. A build step a test product plans before its tree is configured runs this, so the
closure is read once it exists.

Usage: build_closure.py <tree> [--config C] [--closures NAME...] [--targets T...]
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

import link_closure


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
    args = parser.parse_args(argv)
    if not args.closures and not args.targets:
        parser.error("name a closure or a target")
    return subprocess.run(
        command(args.tree, args.closures, args.targets, args.config), check=False
    ).returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
