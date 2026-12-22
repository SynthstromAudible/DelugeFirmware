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

Gate moves:
    no file the branch adds outside src/deluge is a 70%-or-closer copy of a file in it, by git's rename and copy
    detection over every file (no rename limit), unless a [[moved]] entry with a reason names the pair or the file
    holds nothing but comments, module declarations and imports; a skipped detection fails rather than passing
    unproven
"""

from __future__ import annotations

import argparse
import re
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


class DetectionSkipped(RuntimeError):
    """git gave up on inexact copy detection, so an absent copy proves nothing."""


# The warnings git prints, to stderr only, when it gives up on inexact rename or copy detection.
SKIP_WARNINGS = (
    "rename detection was skipped",
    "renameLimit",
    "only found copies from modified paths",
)


def detection_skipped(stderr: str) -> bool:
    return any(warning in stderr for warning in SKIP_WARNINGS)


def git_moves(repo: Path, diff_args: list[str]) -> list[Move]:
    """Every rename and copy git finds in the diff @p diff_args names, at THRESHOLD percent or more.

    -l0 lifts diff.renameLimit: --find-copies-harder makes every file a copy source, and past the limit git would
    silently find exact copies only. If git still reports skipping detection, DetectionSkipped is raised.
    """
    result = subprocess.run(
        [
            "git",
            "diff",
            *diff_args,
            f"-M{THRESHOLD}%",
            f"-C{THRESHOLD}%",
            "--find-copies-harder",
            "-l0",
            "--name-status",
            "-z",
        ],
        cwd=repo,
        capture_output=True,
        text=True,
        check=True,
    )
    if detection_skipped(result.stderr):
        raise DetectionSkipped(result.stderr.strip())
    out = result.stdout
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
        missing = [key for key in ("from", "to", "reason") if not entry.get(key)]
        if missing:
            raise ValueError(
                f"{table}: a [[moved]] entry for {entry.get('from')} has no {', '.join(missing)}"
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


DECLARATION = re.compile(r"^(?:export\s+)?(?:module\b|import\b)")


def holds_code(text: str) -> bool:
    """Whether @p text has a line beyond comments, blank lines, module declarations and imports: a file of those
    alone (a module's primary interface naming its partitions) copies nothing, whatever licence it shares."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    for line in text.splitlines():
        line = line.split("//", 1)[0].strip()
        if line and not DECLARATION.match(line):
            return True
    return False


def dest_text(repo: Path, diff_args: list[str], path: str) -> str:
    """@p path as the diff @p diff_args leaves it: staged, or at HEAD."""
    rev = ":" if diff_args == ["--cached"] else "HEAD:"
    return subprocess.run(
        ["git", "show", f"{rev}{path}"],
        cwd=repo,
        capture_output=True,
        text=True,
        check=True,
    ).stdout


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
    if args.branch:
        try:
            diff_args = [merge_base(repo, args.branch), "HEAD"]
        except subprocess.CalledProcessError:
            print(
                f"check_moves: no merge base with {args.branch} (fetch it, or name the remote's, e.g. origin/next)",
                file=sys.stderr,
            )
            return 2
    else:
        diff_args = ["--cached"]
    try:
        moves = git_moves(repo, diff_args)
    except DetectionSkipped as skipped:
        print(
            f"check_moves: git skipped copy detection, so copies cannot be ruled out:\n{skipped}",
            file=sys.stderr,
        )
        return 1
    found = [
        move
        for move in legacy_moves(moves, legacy, load_allowed(table))
        if holds_code(dest_text(repo, diff_args, move.dest))
    ]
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
