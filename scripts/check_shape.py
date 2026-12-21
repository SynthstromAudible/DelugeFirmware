#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The shape gate: every library outside the legacy tree only loses principle-3 findings.

Principle 3 of docs/dev/code_layout_north_star.md says code outside src/deluge is modern, idiomatic C++23: house
names, no C arrays, no mutable globals, no macros, no unscoped enums. This script runs those checks
(tidy_scope.SHAPE_CHECKS) over whole files, adds the house checks clang-tidy cannot express (enumerator_case: a
one-word ALL-CAPS enumerator, which its CamelCase accepts), and counts them per file and check against
scripts/tidy_baseline.txt. A
count may not rise above its row; a file with no row allows none. A file clang-tidy could not parse fails, whatever
its counts, because no findings from it prove nothing.

--update rewrites the baseline from a full sweep. It lowers rows and drops fixed ones; it refuses to raise a row, to
write a row for a file that had none (unless the file is a rename of one that had it, or no baseline file exists yet:
the first recording), and to write any row for a library or directory the table marks clean. --adopt CHECK records a house check's
rows once, as a first recording for that check alone, and only while the baseline holds none of them and the check
is not in enumerator_case.ADOPTED_CHECKS, which names it for good once its rows are recorded. A library or
directory marked clean allows no finding at all, whatever rows remain. Rows of files that no longer exist fail the check; --prune drops them.

Needs build/compile_commands.json (`./dbt configure`; the tree regenerates what a changed CMakeLists.txt left stale
before it is read) and the clang-tidy installed with the compiler it names, at the
compiler's version and at least tidy_scope.TIDY_MIN_MAJOR ($CLANG_TIDY overrides where it is found; tidy_scope.find_tidy).

Usage:
    scripts/check_shape.py FILE...          # check FILE... (those in scope), whole files
    scripts/check_shape.py --all            # check every file in scope
    scripts/check_shape.py --all --update   # rewrite the baseline
    scripts/check_shape.py --all --list     # print every count as file<TAB>check<TAB>count
    scripts/check_shape.py --all --update --adopt house-enumerator-case   # record a new house check's rows once
    scripts/check_shape.py --prune          # drop the rows of files that no longer exist

Gate shape:
    every library outside the legacy tree, checked whole file by whole file with clang-tidy's principle-3 checks and
    the house checks (one-word ALL-CAPS enumerators), has no more findings per file and check than scripts/tidy_baseline.txt holds; a file clang-tidy cannot parse, a
    row for a file that no longer exists, and any finding in a library or directory marked clean all fail
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from collections import Counter
from collections.abc import Callable, Iterable
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import check_layers
from enumerator_case import (
    ADOPTED_CHECKS,
    ALL_CAPS_ENUMERATOR,
    HOUSE_CHECKS,
    all_caps_enumerators,
)
from tidy_scope import (
    Finding,
    build_compiler,
    build_modules,
    current_database,
    in_scope,
    parse_findings,
    scope_files,
    shape_check_of,
    shared_pass,
    staged_tree,
    tidy_binary,
    version_problem,
)
from tidy_shared import shared_inputs

REPO = Path(__file__).resolve().parent.parent
HEADER = "# Shape baseline: file<TAB>check<TAB>count. A count may only fall.\n"

Counts = dict[tuple[str, str], int]
Runner = Callable[[str], tuple[list[Finding], list[str]]]


def canonical_check(check: str) -> str | None:
    """The shape check @p check names, among clang-tidy's comma-joined aliases, or None if it names none."""
    return next(
        (
            shape
            for name in check.split(",")
            if (shape := shape_check_of(name)) is not None
        ),
        None,
    )


def shape_counts(findings: Iterable[Finding]) -> Counts:
    counts: Counter[tuple[str, str]] = Counter()
    for finding in findings:
        check = canonical_check(finding.check)
        if check is not None:
            counts[(finding.file, check)] += 1
    return dict(counts)


def house_counts(repo: Path, files: Iterable[str]) -> Counts:
    """The house checks' counts per file: what the shape needs that clang-tidy cannot see."""
    counts: Counts = {}
    for file in files:
        text = (repo / file).read_text(errors="replace")
        if found := all_caps_enumerators(text):
            counts[(file, ALL_CAPS_ENUMERATOR)] = len(found)
    return counts


def problems(
    counts: Counts, baseline: Counts, checked: set[str], clean: set[str] = frozenset()
) -> list[str]:
    """Each count of a checked file above its baseline row (a missing row, or a clean library, allows none)."""
    with_rows = {file for file, _ in baseline}
    found = []
    for (file, check), count in sorted(counts.items()):
        allowed = 0 if file in clean else baseline.get((file, check), 0)
        if file in checked and count > allowed:
            message = (
                f"{file}: {check} count {count} > baseline {allowed} "
                "(code outside src/deluge is house style: north star principle 3)"
            )
            if file not in with_rows and file not in clean:
                message += (
                    "; if this file is a rename of one with rows, stage the rename (git add) and run "
                    "scripts/check_shape.py --all --update to carry them"
                )
            found.append(message)
    return found


def stale_rows(baseline: Counts, repo: Path) -> list[str]:
    """The baseline's files that no longer exist."""
    return sorted({file for file, _ in baseline if not (repo / file).is_file()})


def updated(
    counts: Counts,
    baseline: Counts,
    renames: dict[str, str],
    clean: set[str],
    first: bool = False,
    adopt: str | None = None,
) -> tuple[Counts, list[str]]:
    """The baseline a full sweep's @p counts make, and what it refuses to record.

    @p renames maps a renamed file's new path to its old one; @p clean is the files of libraries marked clean;
    @p first records everything, and is true only when no baseline file exists (an empty one holds every file at
    none); @p adopt names a house check whose rows are all recorded, as a first recording for that check alone.
    """
    new: Counts = {}
    refused: list[str] = []
    for (file, check), count in sorted(counts.items()):
        if count == 0:
            continue
        if file in clean:
            refused.append(
                f"{file}: {check} count {count} in a library or directory marked clean, which allows none"
            )
            continue
        allowed = baseline.get((file, check))
        if allowed is None and file in renames:
            allowed = baseline.get((renames[file], check))
        if first or check == adopt or (allowed is not None and count <= allowed):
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
        encoding="utf-8",
        errors="replace",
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


def default_runner(
    repo: Path, config: check_layers.Config, files: list[str]
) -> Runner | str:
    """clang-tidy over one of @p files with the shape checks only, or why it cannot run. Every file's modules are built
    first, as the tidy and includes gates build theirs: a build during the parallel pass would rewrite a module (BMI)
    that another file's clang-tidy is reading."""
    database = current_database(repo / "build" / "compile_commands.json")
    if isinstance(database, str):
        return f"check_shape: {database}"
    problem = version_problem(tidy_binary(), build_compiler())
    if problem:
        return f"check_shape: {problem}"
    problem = build_modules(
        [shared_inputs(repo, config, database, path).entry for path in files]
    )
    if problem:
        return f"check_shape: {problem}"
    # The pass is the one the clang-tidy and includes gates share (shared_pass()): its other checks' findings count
    # nothing here (shape_counts()). Each file's flags are read again now the build has made the modules a borrowed
    # entry's flags name.

    def run(path: str) -> tuple[list[Finding], list[str]]:
        judged = shared_inputs(repo, config, database, path)
        shared = shared_pass(
            repo,
            path,
            judged.directory,
            judged.flags,
            judged.language,
            judged.ignore_headers,
            tidy_binary(),
            full=True,
            tree=staged_tree(),
        )
        return parse_findings(shared.output, repo, path)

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
    parser.add_argument(
        "--prune",
        action="store_true",
        help="drop the baseline rows of files that no longer exist (runs no clang-tidy)",
    )
    parser.add_argument(
        "--adopt",
        metavar="CHECK",
        help="record a house check's rows once (with --all --update)",
    )
    parser.add_argument("--repo", type=Path, default=REPO, help=argparse.SUPPRESS)
    parser.add_argument("--baseline", type=Path, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    if (args.update or args.list) and not args.all:
        print("check_shape: --update and --list need --all", file=sys.stderr)
        return 2
    if args.adopt is not None and not (args.all and args.update):
        print("check_shape: --adopt needs --all --update", file=sys.stderr)
        return 2
    if args.adopt is not None and args.adopt not in HOUSE_CHECKS:
        print(
            f"check_shape: --adopt takes a house check ({', '.join(HOUSE_CHECKS)}), not {args.adopt}",
            file=sys.stderr,
        )
        return 2

    repo = args.repo
    config = check_layers.load_config(repo / "scripts" / "layers.toml")
    baseline_path = args.baseline or repo / "scripts" / "tidy_baseline.txt"
    baseline = check_layers.load_baseline(baseline_path)
    if args.adopt in ADOPTED_CHECKS:
        print(
            f"check_shape: {args.adopt} is already adopted (enumerator_case.ADOPTED_CHECKS); its rows only fall",
            file=sys.stderr,
        )
        return 2
    if args.adopt is not None and any(check == args.adopt for _, check in baseline):
        print(
            f"check_shape: the baseline already holds {args.adopt} rows; --adopt records a check once",
            file=sys.stderr,
        )
        return 2
    stale = stale_rows(baseline, repo)
    if args.prune:
        write_baseline(
            baseline_path,
            {key: n for key, n in baseline.items() if key[0] not in stale},
        )
        print(f"dropped the rows of {len(stale)} file(s) that no longer exist")
        return 0
    if stale and not args.update:
        for file in stale:
            print(
                f"{file}: baseline rows for a file that no longer exists; run scripts/check_shape.py --prune"
            )
        return 1
    files = (
        scope_files(config, repo)
        if args.all
        else [f for f in args.files if in_scope(config, repo, f)]
    )
    if not files:
        return 0
    if run is None:
        runner = default_runner(repo, config, files)
        if isinstance(runner, str):
            print(runner, file=sys.stderr)
            return 1
        run = runner

    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        results = list(pool.map(run, files))
    errors = [error for _, file_errors in results for error in file_errors]
    counts = shape_counts(finding for findings, _ in results for finding in findings)
    counts.update(house_counts(repo, files))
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

    clean = {f for f in files if check_layers.is_clean(config, f)}
    if args.update:
        first = not baseline_path.exists()
        new, refused = updated(
            counts,
            baseline,
            {} if first else staged_renames(repo),
            clean,
            first=first,
            adopt=args.adopt,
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

    found = problems(counts, baseline, set(files), clean)
    if found:
        print("\n".join(found))
        print(
            f"\ncheck_shape: {len(found)} count(s) above the baseline", file=sys.stderr
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
