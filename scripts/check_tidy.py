#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""clang-tidy on the lines a commit changes, in every library outside the legacy tree.

The libraries are the src/ directories scripts/layers.toml lists, the legacy tree excepted (tidy_scope.in_scope).
Each file is checked with the .clang-tidy that governs it: src/.clang-tidy, plus a library's own stricter one where
it has one. Only the staged lines are checked, so general lint is cleaned as code is touched rather than all at once.
The principle-3 checks (tidy_scope.SHAPE_CHECKS, and their aliases) are left out: check_shape.py counts them over whole files.

Each file is checked on its own: a source file with its library's compile flags (the libraries are unity-built,
so their sources are not compile-database entries), a header as a C++ header with the same flags, which also
holds every header to compiling standalone. Any finding, or any compiler error, fails the check.

Needs build/compile_commands.json (`./dbt configure`; the tree regenerates what a changed CMakeLists.txt left stale
before it is read) and the clang-tidy installed with the compiler it names, at the
compiler's version and at least tidy_scope.TIDY_MIN_MAJOR ($CLANG_TIDY overrides where it is found; tidy_scope.find_tidy).

Usage:
    scripts/check_tidy.py FILE...           # check the staged lines of FILE...
    scripts/check_tidy.py --all-lines FILE...  # check every line
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import check_layers
from tidy_scope import (
    build_compiler,
    build_modules,
    current_database,
    general_findings,
    in_scope,
    parse_findings,
    shared_pass,
    staged_tree,
    tidy_binary,
    version_problem,
)
from tidy_shared import SharedInputs, shared_inputs

REPO = Path(__file__).resolve().parent.parent
DATABASE = REPO / "build" / "compile_commands.json"

HUNK = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@")


_STAGED: dict[str, list[list[int]]] | None = None


def staged_lines(path: str) -> list[list[int]]:
    """The staged hunks' added and changed line ranges of @p path, as [first, last] pairs.

    The diff follows renames, so a moved file's unchanged lines are not counted as changed.
    """
    global _STAGED
    if _STAGED is None:
        diff = subprocess.run(
            ["git", "diff", "--cached", "-M", "--unified=0", "--no-color"],
            cwd=REPO,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            check=True,
        ).stdout
        _STAGED = {}
        current = None
        for line in diff.splitlines():
            if line.startswith("+++ "):
                current = line[6:] if line.startswith("+++ b/") else None
                if current is not None:
                    _STAGED.setdefault(current, [])
                continue
            match = HUNK.match(line)
            if match and current is not None:
                first, count = int(match.group(1)), int(match.group(2) or "1")
                if count:
                    _STAGED[current].append([first, first + count - 1])
    return _STAGED.get(path, [])


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("files", nargs="*")
    parser.add_argument(
        "--all-lines",
        action="store_true",
        help="check every line, not only the staged ones",
    )
    options = parser.parse_args()

    config = check_layers.load_config(REPO / "scripts" / "layers.toml")
    files = [
        f for f in options.files if in_scope(config, REPO, f) and (REPO / f).exists()
    ]
    if not files:
        return 0
    database = current_database(DATABASE)
    if isinstance(database, str):
        print(f"check_tidy: {database}", file=sys.stderr)
        return 1
    problem = version_problem(tidy_binary(), build_compiler())
    if problem:
        print(f"check_tidy: {problem}", file=sys.stderr)
        return 1
    checked = []
    for path in files:
        ranges = None if options.all_lines else staged_lines(path)
        if ranges != []:
            checked.append((path, ranges))
    # Compiled as the include gate's device config compiles it, so the three gates read one pass. Every file's modules
    # are built before any is judged, and each file's flags are read once they are: a borrowed entry's flags name the
    # modules built when they are read.
    problem = build_modules(
        [shared_inputs(REPO, config, database, path).entry for path, _ in checked]
    )
    if problem:
        print(f"check_tidy: {problem}", file=sys.stderr)
        return 1
    jobs = [
        (path, shared_inputs(REPO, config, database, path), ranges)
        for path, ranges in checked
    ]

    def check(job: tuple[str, SharedInputs, list[list[int]] | None]) -> list[str]:
        path, inputs, ranges = job
        shared = shared_pass(
            REPO,
            path,
            inputs.directory,
            inputs.flags,
            inputs.language,
            inputs.ignore_headers,
            tidy_binary(),
            full=True,
            tree=staged_tree(),
        )
        found, errors = parse_findings(shared.output, REPO, path)
        found = general_findings(found, ranges)
        return errors + [
            f"{REPO / f.file}:{f.line}: {f.message} [{f.check}]" for f in found
        ]

    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        results = list(pool.map(check, jobs))

    findings = [line for result in results for line in result]
    if findings:
        print("\n".join(findings))
        print(f"\ncheck_tidy: {len(findings)} finding(s)", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
