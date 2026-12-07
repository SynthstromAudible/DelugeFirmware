#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The shape gate: every library outside the legacy tree only loses principle-3 findings.

Principle 3 of docs/dev/code_layout_north_star.md says code outside src/deluge is modern, idiomatic C++23: house
names, no C arrays, no mutable globals, no macros, no unscoped enums. This script runs those checks
(tidy_scope.SHAPE_CHECKS) over whole files and counts them per file and check against scripts/tidy_baseline.txt. A
count may not rise above its row; a file with no row allows none. A file clang-tidy could not parse fails, whatever
its counts, because no findings from it prove nothing.

--update rewrites the baseline from a full sweep. It lowers rows and drops fixed ones; it refuses to raise a row, to
write a row for a file that had none (unless the file is a rename of one that had it, or the baseline is being
recorded for the first time), and to write any row for a library the table marks clean.

Needs build/compile_commands.json (`./dbt configure`) and clang-tidy at tidy_scope.TIDY_VERSION ($CLANG_TIDY, else
the one on PATH; the pre-commit hook installs it).

Usage:
    scripts/check_shape.py FILE...          # check FILE... (those in scope), whole files
    scripts/check_shape.py --all            # check every file in scope
    scripts/check_shape.py --all --update   # rewrite the baseline
    scripts/check_shape.py --all --list     # print every count as file<TAB>check<TAB>count
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from collections import Counter
from collections.abc import Callable, Iterable
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import check_layers
from tidy_scope import (
    SHAPE_CHECKS,
    TIDY_VERSION,
    Finding,
    flags_for,
    in_scope,
    parse_findings,
    run_tidy,
    scope_files,
    tidy_binary,
    tidy_version,
)

REPO = Path(__file__).resolve().parent.parent
HEADER = "# Shape baseline: file<TAB>check<TAB>count. A count may only fall.\n"

Counts = dict[tuple[str, str], int]
Runner = Callable[[str], tuple[list[Finding], list[str]]]


def canonical_check(check: str) -> str | None:
    """The shape check @p check names, among clang-tidy's comma-joined aliases, or None if it names none."""
    return next((name for name in check.split(",") if name in SHAPE_CHECKS), None)


def shape_counts(findings: Iterable[Finding]) -> Counts:
    counts: Counter[tuple[str, str]] = Counter()
    for finding in findings:
        check = canonical_check(finding.check)
        if check is not None:
            counts[(finding.file, check)] += 1
    return dict(counts)


def problems(counts: Counts, baseline: Counts, checked: set[str]) -> list[str]:
    """Each count of a checked file above its baseline row (a missing row allows none)."""
    found = []
    for (file, check), count in sorted(counts.items()):
        allowed = baseline.get((file, check), 0)
        if file in checked and count > allowed:
            found.append(
                f"{file}: {check} count {count} > baseline {allowed} "
                "(code outside src/deluge is house style: north star principle 3)"
            )
    return found


def updated(
    counts: Counts, baseline: Counts, renames: dict[str, str], clean: set[str]
) -> tuple[Counts, list[str]]:
    """The baseline a full sweep's @p counts make, and what it refuses to record.

    @p renames maps a renamed file's new path to its old one; @p clean is the files of libraries marked clean.
    """
    first = not baseline
    new: Counts = {}
    refused: list[str] = []
    for (file, check), count in sorted(counts.items()):
        if count == 0:
            continue
        if file in clean:
            refused.append(
                f"{file}: {check} count {count} in a library marked clean, which allows none"
            )
            continue
        allowed = baseline.get((file, check))
        if allowed is None and file in renames:
            allowed = baseline.get((renames[file], check))
        if first or (allowed is not None and count <= allowed):
            new[(file, check)] = count
        else:
            refused.append(
                f"{file}: {check} count {count} > baseline {allowed or 0}, which --update may not raise"
            )
    return new, refused


def staged_renames(repo: Path) -> dict[str, str]:
    """Each file renamed since HEAD (staged or not), new path to old; none outside a repository with a HEAD."""
    result = subprocess.run(
        ["git", "diff", "-M50%", "--name-status", "-z", "--diff-filter=R", "HEAD"],
        cwd=repo,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        return {}
    out = result.stdout
    fields = [field for field in out.split("\0") if field]
    renames = {}
    for i in range(0, len(fields) - 2, 3):
        old, new = fields[i + 1], fields[i + 2]
        renames[new] = old
    return renames


def write_baseline(path: Path, counts: Counts) -> None:
    path.write_text(
        HEADER
        + "".join(
            f"{file}\t{check}\t{count}\n"
            for (file, check), count in sorted(counts.items())
        )
    )


def default_runner(repo: Path, config: check_layers.Config) -> Runner | str:
    """clang-tidy over one file with the shape checks only, or why it cannot run."""
    database_path = repo / "build" / "compile_commands.json"
    if not database_path.exists():
        return (
            "check_shape: build/compile_commands.json is missing; run ./dbt configure"
        )
    version = tidy_version(tidy_binary())
    if version != TIDY_VERSION:
        return f"check_shape: clang-tidy {TIDY_VERSION} is required (found {version or 'none'})"
    database = json.loads(database_path.read_text())
    checks = "-*," + ",".join(SHAPE_CHECKS)

    def run(path: str) -> tuple[list[Finding], list[str]]:
        directory, flags = flags_for(database, config, path)
        return parse_findings(
            run_tidy(repo, path, directory, flags, checks), repo, path
        )

    return run


def main(argv: list[str] | None = None, run: Runner | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("files", nargs="*")
    parser.add_argument("--all", action="store_true", help="check every file in scope")
    parser.add_argument(
        "--update", action="store_true", help="rewrite the baseline (with --all)"
    )
    parser.add_argument(
        "--list", action="store_true", help="print every count (with --all)"
    )
    parser.add_argument("--repo", type=Path, default=REPO, help=argparse.SUPPRESS)
    parser.add_argument("--baseline", type=Path, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    if (args.update or args.list) and not args.all:
        print("check_shape: --update and --list need --all", file=sys.stderr)
        return 2

    repo = args.repo
    config = check_layers.load_config(repo / "scripts" / "layers.toml")
    baseline_path = args.baseline or repo / "scripts" / "tidy_baseline.txt"
    files = (
        scope_files(config, repo)
        if args.all
        else [f for f in args.files if in_scope(config, f)]
    )
    if not files:
        return 0
    if run is None:
        runner = default_runner(repo, config)
        if isinstance(runner, str):
            print(runner, file=sys.stderr)
            return 1
        run = runner

    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        results = list(pool.map(run, files))
    errors = [error for _, file_errors in results for error in file_errors]
    counts = shape_counts(finding for findings, _ in results for finding in findings)
    if errors:
        print("\n".join(errors))
        print(
            f"\ncheck_shape: clang-tidy could not parse {len(errors)} place(s); fix them first",
            file=sys.stderr,
        )
        return 1

    if args.list:
        for (file, check), count in sorted(counts.items()):
            print(f"{file}\t{check}\t{count}")
        return 0

    baseline = check_layers.load_baseline(baseline_path)
    if args.update:
        clean = {
            f
            for f in files
            if (library := check_layers.owner(config, f)) is not None and library.clean
        }
        new, refused = updated(
            counts, baseline, staged_renames(repo) if baseline else {}, clean
        )
        if refused:
            print("\n".join(refused))
            print(
                f"\ncheck_shape: {len(refused)} row(s) refused; baseline not written",
                file=sys.stderr,
            )
            return 1
        write_baseline(baseline_path, new)
        print(
            f"wrote {len(new)} entries ({sum(new.values())} findings) to {baseline_path}"
        )
        return 0

    found = problems(counts, baseline, set(files))
    if found:
        print("\n".join(found))
        print(
            f"\ncheck_shape: {len(found)} count(s) above the baseline", file=sys.stderr
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
