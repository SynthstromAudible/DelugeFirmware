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

Needs build/compile_commands.json (`./dbt configure`). The pre-commit hook installs the pinned clang-tidy;
run by hand, the clang-tidy on PATH (or $CLANG_TIDY) must be that version.

Usage:
    scripts/check_tidy.py FILE...           # check the staged lines of FILE...
    scripts/check_tidy.py --all-lines FILE...  # check every line
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import check_layers
from tidy_scope import (
    TIDY_VERSION,
    flags_for,
    general_checks,
    in_scope,
    parse_findings,
    run_tidy,
    tidy_binary,
    tidy_version,
)

REPO = Path(__file__).resolve().parent.parent
DATABASE = REPO / "build" / "compile_commands.json"
# General lint only: the shape checks are check_shape.py's.
GENERAL_CHECKS = general_checks()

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
    if not DATABASE.exists():
        print(
            "check_tidy: build/compile_commands.json is missing; run ./dbt configure",
            file=sys.stderr,
        )
        return 1
    version = tidy_version(tidy_binary())
    if version != TIDY_VERSION:
        print(
            f"check_tidy: clang-tidy {TIDY_VERSION} is required (found {version or 'none'})",
            file=sys.stderr,
        )
        return 1

    with open(DATABASE) as f:
        database = json.load(f)
    jobs = []
    for path in files:
        ranges = None if options.all_lines else staged_lines(path)
        if ranges == []:
            continue
        directory, flags = flags_for(database, config, path)
        jobs.append((path, directory, flags, ranges))

    def check(job: tuple[str, str, list[str], list[list[int]] | None]) -> list[str]:
        path, directory, flags, ranges = job
        found, errors = parse_findings(
            run_tidy(REPO, path, directory, flags, GENERAL_CHECKS, ranges), REPO, path
        )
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
