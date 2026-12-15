#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""build_upstream_image.py -- build an upstream commit's firmware as a delugemu image.

An oracle for the flows is upstream's own firmware: a pull request we port (#5425) or upstream `main`. This builds that commit
in a worktree of its own (`.superpowers/wt/upstream-<commit>`, detached), with the commit's own `dbt` and this
repository's toolchain, as a release build, and copies the ELF where it is asked for.

    tools/build_upstream_image.py 9bdd98940 .superpowers/estate/emu/upstream-5425-9bdd98940.elf

Exit codes: 0 the ELF is written; 1 the build failed (its log is named); 2 a usage error.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent


class BuildError(Exception):
    pass


@dataclass(frozen=True)
class Step:
    argv: list[str]
    cwd: Path | None = None
    env: dict[str, str] = field(default_factory=dict)


def main_checkout(common_dir: Path) -> Path:
    """The main checkout of a repository whose common git directory is @p common_dir: upstream worktrees go there,
    whichever linked worktree runs this."""
    return common_dir.resolve().parent


def worktree_of(commit: str, repo: Path) -> Path:
    return repo / ".superpowers" / "wt" / f"upstream-{commit}"


def commands(commit: str, repo: Path, toolchain: Path | None = None) -> list[Step]:
    """The steps that build @p commit: a detached worktree (unless one is there), then its dbt's release build with
    @p toolchain's toolchain (default: @p repo's)."""
    tree = worktree_of(commit, repo)
    steps = []
    if not tree.exists():
        steps.append(
            Step(
                [
                    "git",
                    "-C",
                    str(repo),
                    "worktree",
                    "add",
                    "--detach",
                    str(tree),
                    commit,
                ]
            )
        )
    # A worktree's .git is a file, which upstream's dbt takes for no clone: sync its submodules here and tell dbt not to
    steps.append(
        Step(["git", "-C", str(tree), "submodule", "update", "--init", "--depth", "1"])
    )
    steps.append(
        Step(
            ["./dbt", "build", "release"],
            cwd=tree,
            env={"DBT_TOOLCHAIN_PATH": str(toolchain or repo), "DBT_NO_SYNC": "1"},
        )
    )
    return steps


def release_elf(tree: Path) -> Path:
    """The one ELF the release build of @p tree left."""
    elves = sorted((tree / "build" / "Release").glob("*.elf"))
    if len(elves) != 1:
        raise BuildError(
            f"expected one ELF in {tree / 'build' / 'Release'}, found {len(elves)}"
        )
    return elves[0]


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("commit")
    ap.add_argument("out", type=Path)
    ap.add_argument("--log", type=Path, help="build log (default: beside OUT, .log)")
    args = ap.parse_args(argv)
    common = subprocess.run(
        ["git", "-C", str(HERE), "rev-parse", "--git-common-dir"],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip()
    repo = main_checkout(HERE / common)
    log = args.log or args.out.with_suffix(".log")
    log.parent.mkdir(parents=True, exist_ok=True)
    with log.open("w") as out:
        toolchain = os.environ.get("DBT_TOOLCHAIN_PATH")
        for step in commands(args.commit, repo, Path(toolchain) if toolchain else None):
            env = dict(os.environ, **step.env)
            if subprocess.run(
                step.argv,
                cwd=step.cwd,
                env=env,
                stdout=out,
                stderr=subprocess.STDOUT,
                check=False,
            ).returncode:
                print(
                    f"build_upstream_image: {' '.join(step.argv)} failed; log {log}",
                    file=sys.stderr,
                )
                return 1
    try:
        elf = release_elf(worktree_of(args.commit, repo))
    except BuildError as error:
        print(f"build_upstream_image: {error}; log {log}", file=sys.stderr)
        return 1
    args.out.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(elf, args.out)
    print(f"build_upstream_image: {elf.name} -> {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
