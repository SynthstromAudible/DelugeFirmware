#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The move gate: nothing leaves src/deluge by copy.

Principle 3 of docs/dev/code_layout_north_star.md says code leaves the legacy tree by rewrite, never moved. This
script asks git's own rename and copy detection whether a file added outside the legacy tree is a copy of a file in
it, at THRESHOLD percent similarity or more, and fails naming each pair. A copy whose legacy original stays counts as
well as a move. A move between libraries outside the legacy tree is not judged.

A file the north star says moves as it is (a vendor file into third_party/ or platform/, new code written in the
legacy tree) is let through by a [[moved]] entry in scripts/layers.toml naming the pair and the reason.

Usage:
    scripts/check_moves.py                  # the staged changes
    scripts/check_moves.py --branch next    # every change since the branch left next, so a copy spread over
                                            # several commits is still one copy
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

import check_layers
import tomllib

REPO = Path(__file__).resolve().parent.parent
THRESHOLD = 70


@dataclass(frozen=True)
class Move:
    similarity: int
    source: str
    dest: str


def git_moves(repo: Path, diff_args: list[str]) -> list[Move]:
    """Every rename and copy git finds in the diff @p diff_args names, at THRESHOLD percent or more."""
    out = subprocess.run(
        [
            "git",
            "diff",
            *diff_args,
            f"-M{THRESHOLD}%",
            f"-C{THRESHOLD}%",
            "--find-copies-harder",
            "--name-status",
            "-z",
        ],
        cwd=repo,
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    fields = out.split("\0")
    moves = []
    i = 0
    while i < len(fields) and fields[i]:
        status = fields[i]
        if status[0] in "RC":
            moves.append(Move(int(status[1:]), fields[i + 1], fields[i + 2]))
            i += 3
        else:
            i += 2
    return moves


def load_allowed(table: Path) -> set[tuple[str, str]]:
    """The (from, to) pairs scripts/layers.toml's [[moved]] entries let through; each must say why."""
    allowed = set()
    for entry in tomllib.loads(table.read_text()).get("moved", []):
        if not entry.get("reason"):
            raise ValueError(
                f"{table}: a [[moved]] entry for {entry.get('from')} says no reason"
            )
        allowed.add((entry["from"], entry["to"]))
    return allowed


def legacy_moves(
    moves: list[Move], legacy: str, allowed: set[tuple[str, str]]
) -> list[Move]:
    """The moves from the legacy tree to src/ outside it that no allowed pair names."""
    prefix = legacy.rstrip("/") + "/"
    return [
        move
        for move in moves
        if move.source.startswith(prefix)
        and move.dest.startswith("src/")
        and not move.dest.startswith(prefix)
        and (move.source, move.dest) not in allowed
    ]


def merge_base(repo: Path, base: str) -> str:
    return subprocess.run(
        ["git", "merge-base", base, "HEAD"],
        cwd=repo,
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--branch", metavar="BASE", help="judge every change since the branch left BASE"
    )
    parser.add_argument("--repo", type=Path, default=REPO, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    repo = args.repo
    table = repo / "scripts" / "layers.toml"
    legacy = check_layers.load_config(table).tree.legacy
    diff_args = [merge_base(repo, args.branch), "HEAD"] if args.branch else ["--cached"]
    found = legacy_moves(git_moves(repo, diff_args), legacy, load_allowed(table))
    for move in found:
        print(
            f"{move.dest}: a {move.similarity}% copy of {move.source}; "
            f"code leaves {legacy} by rewrite (north star principle 3)"
        )
    if found:
        print(
            f"\ncheck_moves: {len(found)} file(s) copied out of {legacy}",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
