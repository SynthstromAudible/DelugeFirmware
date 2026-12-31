# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""dsp-diff's comparison: the DSP primitives' outputs from the host test tree (the portable branches, NEON through
SIMDe) and the ARM test tree (the A9's fast paths, under qemu), per optimisation level, must be byte-identical; a
difference is a host portability bug. Each tree's dsp_diff ctests write <tree>/dsp-diff/<program>-<level>.txt first
(CMakeLists.txt beside this file).

Gate dsp-diff:
    the portable DSP primitives (dsp_diff.cpp) built at -O0 and -O2 in the host tree, taking their portable branches,
    and in the ARM tree, taking the A9's fast paths under qemu, print byte-identical results over a deterministic input
    set: any difference is a host portability bug, or undefined behaviour the optimiser exploits differently

Usage: compare.py [--run-ctests] [<host tree> <arm tree>]
    The trees default to build/test-host and build/test-arm. --run-ctests runs each tree's dsp_diff ctests first (the
    gate's command).
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

# The text a difference shows for a tree that has no such output, or whose output has ended.
MISSING = "<missing>"
END = "<end>"
ROOT = Path(__file__).resolve().parents[3]

sys.path.insert(0, str(ROOT / "scripts/tasks"))
import test_builds as tb

# Each tree's ctest arguments beyond the name filter: the host tree is multi-config.
CTEST_CONFIG = {"host": ["-C", "Debug"], "arm": []}


@dataclass(frozen=True)
class Difference:
    """Where an output first differs: its file, the line (from 1; 0 when a tree lacks the file) and each tree's text."""

    name: str
    line: int
    host: str
    arm: str


def _outputs(tree: Path) -> dict[str, Path]:
    return {path.name: path for path in sorted((tree / "dsp-diff").glob("*.txt"))}


def _first_line(path: Path) -> str:
    """What `path` shows of itself in a difference: its first line, or END when it is empty."""
    lines = path.read_text().splitlines()
    return lines[0] if lines else END


def differences(host: Path, arm: Path) -> list[Difference]:
    """The first difference of each output the two trees wrote, by name."""
    host_outputs, arm_outputs = _outputs(host), _outputs(arm)
    found = []
    for name in sorted(host_outputs.keys() | arm_outputs.keys()):
        if name not in host_outputs or name not in arm_outputs:
            found.append(
                Difference(
                    name,
                    0,
                    _first_line(host_outputs[name])
                    if name in host_outputs
                    else MISSING,
                    _first_line(arm_outputs[name]) if name in arm_outputs else MISSING,
                )
            )
            continue
        left = host_outputs[name].read_text().splitlines()
        right = arm_outputs[name].read_text().splitlines()
        for number in range(1, max(len(left), len(right)) + 1):
            x = left[number - 1] if number <= len(left) else END
            y = right[number - 1] if number <= len(right) else END
            if x != y:
                found.append(Difference(name, number, x, y))
                break
    return found


def run_ctests(tree: Path, config: list[str]) -> int:
    """Run `tree`'s dsp_diff ctests, which write its outputs, holding the tree's build lock shared as every reader of a
    test tree does (test_builds.tree_hold): no build relinks a program under them."""
    command = [
        "ctest",
        "--test-dir",
        str(tree),
        *config,
        "-R",
        "^dsp_diff_",
        # A tree without the ctests fails here rather than leaving an earlier run's outputs to be compared.
        "--no-tests=error",
        "--output-on-failure",
    ]
    return subprocess.run(tb.tree_hold(tree, command), check=False).returncode


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--run-ctests", action="store_true")
    parser.add_argument("host", type=Path, nargs="?", default=ROOT / "build/test-host")
    parser.add_argument("arm", type=Path, nargs="?", default=ROOT / "build/test-arm")
    args = parser.parse_args(argv)
    host, arm = args.host, args.arm
    if args.run_ctests:
        for name, tree in (("host", host), ("arm", arm)):
            if result := run_ctests(tree, CTEST_CONFIG[name]):
                print(f"dsp-diff: the {name} tree's dsp_diff ctests failed")
                return result
    if not _outputs(host) or not _outputs(arm):
        print(
            f"dsp-diff: no outputs in {host}/dsp-diff or {arm}/dsp-diff: run each tree's dsp_diff ctests first"
        )
        return 1
    found = differences(host, arm)
    for d in found:
        print(f"DIVERGENCE {d.name} line {d.line}:\n  host {d.host}\n  arm  {d.arm}")
    if found:
        print("FAILED: the host's portable DSP primitives differ from the A9's.")
        return 1
    print(
        f"ALL MATCH: {len(_outputs(host))} outputs, the host's portable DSP primitives bit-identical to the A9's."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
