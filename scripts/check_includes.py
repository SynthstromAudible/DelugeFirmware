#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Every C/C++ file we own includes exactly what it uses, judged under each build config in scripts/includes.toml.

misc-include-cleaner (clang-tidy, pinned) judges each file under every config that builds it: a source where the
config's database compiles it, a header where it compiles standalone. An include is unused only when every judging
config finds it unused; a missing include is inserted only when it resolves under every judging config. Pragmas are
keep and export, each with a reason, exports only in the listed facades. The headers that bring CppSpec's macros come
after every other include. docs/dev/includes.md has the rules.

Needs build/compile_commands.json (`./dbt configure`); configures the host trees itself, and keeps them current.

Usage:
    scripts/check_includes.py                    # check the whole tree
    scripts/check_includes.py FILE...            # check FILE...
    scripts/check_includes.py --reach REF        # check what the changes since REF's merge base reach
    scripts/check_includes.py --fix [FILE...]    # apply the edits, then format
    scripts/check_includes.py --fix --no-remove  # insertions only
"""

from __future__ import annotations

import argparse
import functools
import json
import os
import shutil
import subprocess
import sys
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import check_layers
import includes_edit
import includes_engine
import includes_order
import includes_reach
import includes_rules
import includes_scope
from tidy_scope import (
    build_modules,
    compiler_of,
    current_database,
    in_scope,
    staged_tree,
    tidy_binary,
    tidy_for,
    tree_lock,
    version_problem,
)

REPO = Path(__file__).resolve().parent.parent
# The compilers the host test tree is configured with (as `./dbt test` does).
COMPILER_DEFAULTS = {"CC": "clang", "CXX": "clang++"}
# The variables CMake itself reads when it configures a tree; ours start with DELUGE_ or DBT_.
CONFIGURE_ENV = frozenset(
    {"CC", "CXX", "CFLAGS", "CXXFLAGS", "LDFLAGS", "CMAKE_PREFIX_PATH", "SDKROOT"}
)


def fix_file(
    repo: Path,
    rel_path: str,
    remove: tuple[includes_engine.Removal, ...],
    insert: tuple[includes_engine.Insertion, ...],
    language: str,
    judging: list[tuple[str, dict]],
    errors=includes_engine.syntax_errors,
) -> list[tuple[includes_engine.Removal, str]]:
    """Applies @p rel_path's edits, keeping (with the error it caused) each removal a judging config does not compile
    without; returns the removals kept."""
    path = repo / rel_path
    text, kept = includes_edit.settle(
        path.read_bytes(),
        remove,
        insert,
        lambda candidate: {
            name: errors(repo, rel_path, e, language, candidate) for name, e in judging
        },
    )
    path.write_bytes(text)
    return kept


def judge_file(
    repo: Path,
    layers: check_layers.Config,
    cfg: includes_scope.IncludesConfig,
    entries: dict[str, list[dict]],
    rel_path: str,
    judge=includes_engine.judge,
    resolves=includes_engine.resolves,
    includers: dict[str, set[str]] | None = None,
) -> tuple[includes_rules.Outcome, list[str]]:
    """@p rel_path's combined outcome across the configs that judge it, and its own findings: a source no config
    builds, a source with compiler errors, a header that compiles standalone under no config."""
    header = includes_scope.is_header(rel_path)
    language, judging, entered = includes_scope.judging_entries(
        repo, layers, cfg, entries, rel_path, includers
    )
    judged: dict[str, includes_engine.Judgement] = {}
    used: dict[str, dict] = dict(judging)
    unjudged: list[str] = []
    findings: list[str] = []
    for name, e in judging:
        # The device tree's pass is the one the clang-tidy and shape gates read too, for a file in their scope.
        full = name == includes_scope.DEVICE and in_scope(layers, repo, rel_path)
        verdict = judge(
            repo,
            rel_path,
            e,
            cfg.ignore_headers_for(language),
            language,
            full=full,
            tree=staged_tree(),
        )
        if verdict.errors:
            if not header:
                findings += [
                    f"{rel_path} ({name}): {error}" for error in verdict.errors
                ]
            unjudged.append(name)
            continue
        judged[name] = verdict
    if not judged and not findings:
        findings.append(
            (
                f"{rel_path}: compiles standalone under no build config"
                if entered
                else f"{rel_path}: no build config builds a file that includes it; exclude it in scripts/includes.toml"
            )
            if header
            else f"{rel_path}: no build config builds it; build it or exclude it in scripts/includes.toml"
        )
    outcome = includes_rules.combine(
        judged,
        lambda name, h: resolves(used[name], repo / rel_path, h, language),
        tuple(unjudged),
    )
    return outcome, findings


def _configure_stamp(configure: tuple[str, ...], env: dict[str, str]) -> str:
    """What a tree's own regeneration cannot see change: the command that configures it, and the environment CMake reads
    while it does."""
    read = {
        key: value
        for key, value in env.items()
        if key in CONFIGURE_ENV or key.startswith(("DELUGE_", "DBT_"))
    }
    program = shutil.which(configure[0], path=env.get("PATH"))
    return json.dumps([program, configure, read], sort_keys=True)


def ensure_database(build: includes_scope.BuildConfig) -> Path | None:
    """@p build's compile database. A tree the config says how to configure regenerates what a changed CMake file left
    stale, so a changed dependency pin, CppSpec's say, reaches the headers it judges against; it is configured afresh
    when it never was, when its command or environment changed (_configure_stamp()), or when regenerating fails."""
    path = REPO / build.database
    if not build.configure:
        return path if path.exists() else None
    # Without git's own variables: inside a commit hook GIT_INDEX_FILE and the rest point the dependencies' checkouts
    # at this repository's index, and their updates fail.
    env = {
        key: value
        for key, value in {**COMPILER_DEFAULTS, **os.environ}.items()
        if not key.startswith("GIT_")
    }
    stamp = path.with_name(".includes-configured")
    wanted = _configure_stamp(build.configure, env)
    if path.exists() and stamp.exists() and stamp.read_text() == wanted:
        run = functools.partial(subprocess.run, env=env)
        if not isinstance(current_database(path, run), str):
            return path
    stamp.unlink(missing_ok=True)
    # Its output (dependencies' deprecation warnings) is shown only when configuring fails.
    with tree_lock(path.parent):
        result = subprocess.run(
            list(build.configure),
            cwd=REPO,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            check=False,
        )
    if result.returncode != 0:
        print(result.stdout, file=sys.stderr)
        return None
    if not path.exists():
        return None
    stamp.write_text(wanted)
    return path


def sort_outcomes(
    results: list[tuple[str, includes_rules.Outcome, list[str]]],
    *,
    fix: bool,
    no_remove: bool,
) -> tuple[list[str], list[tuple[str, includes_rules.Outcome, tuple]]]:
    """The findings @p results leave, and the files to fix with the removals to make in each. An edit not made is a
    finding: a check reports every edit, --fix --no-remove the removals it holds back."""
    findings: list[str] = []
    to_fix: list[tuple[str, includes_rules.Outcome, tuple]] = []
    for rel, outcome, own in results:
        findings += own
        findings += [f"{rel}: {message}" for message in outcome.hand]
        remove = () if no_remove else outcome.remove
        if fix and (remove or outcome.insert):
            to_fix.append((rel, outcome, remove))
            findings += [f"{rel}: -{r.line}" for r in outcome.remove if r not in remove]
            continue
        findings += [f"{rel}: -{r.line}" for r in outcome.remove]
        findings += [
            f"{rel}: +{i.header} ({', '.join(outcome.wanted_by[i.header])})"
            for i in outcome.insert
        ]
    return findings, to_fix


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("files", nargs="*")
    parser.add_argument(
        "--fix", action="store_true", help="apply the edits, then format"
    )
    parser.add_argument(
        "--no-remove", action="store_true", help="with --fix: insertions only"
    )
    parser.add_argument(
        "--reach", metavar="REF", help="check what the changes since REF reach"
    )
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    options = parser.parse_args(argv)
    if options.no_remove and not options.fix:
        parser.error("--no-remove applies only with --fix")
    if options.reach and options.files:
        parser.error("--reach chooses the files itself; give it no files")

    cfg = includes_scope.load(REPO / "scripts" / "includes.toml")
    layers = check_layers.load_config(REPO / "scripts" / "layers.toml")
    scope = includes_scope.scope_files(cfg, REPO)
    graph = includes_reach.kept_includers(
        REPO, layers, scope, cfg.include_roots, staged_tree()
    )
    changed = includes_reach.changed_files(REPO, options.reach) if options.reach else []
    if options.reach and not includes_reach.changes_everything(changed):
        files = includes_reach.reach(
            REPO, layers, scope, changed, cfg.facades, cfg.include_roots
        )
    elif options.files and not options.reach:
        files = [
            f
            for f in options.files
            if includes_scope.in_scope(cfg, REPO, f) and (REPO / f).exists()
        ]
    else:
        files = scope
    if not files:
        return 0

    entries: dict[str, list[dict]] = {}
    for build in cfg.configs:
        database = ensure_database(build)
        if database is None:
            how = (
                "configuring it failed (its output is above)"
                if build.configure
                else "run ./dbt configure"
            )
            print(
                f"check_includes: {build.database} is missing; {how}",
                file=sys.stderr,
            )
            return 2
        # A tree configured above is current; one it is not told how to configure regenerates what a changed
        # CMakeLists.txt left stale first.
        loaded = (
            json.loads(database.read_text())
            if build.configure
            else current_database(database)
        )
        if isinstance(loaded, str):
            print(f"check_includes: {build.name}: {loaded}", file=sys.stderr)
            return 2
        # Each tree is judged by its own compiler's clang-tidy, which must be at that compiler's version.
        problem = version_problem(
            tidy_for(loaded[0]) if loaded else tidy_binary(), compiler_of(loaded)
        )
        if problem:
            print(f"check_includes: {build.name}: {problem}", file=sys.stderr)
            return 2
        entries[build.name] = includes_scope.entries_under(loaded, build.build_config)
    # What the judged files import, built in each tree that judges them: their module maps and the modules they name.
    problem = build_modules(
        [
            e
            for rel in files
            for _, e in includes_scope.judging_entries(
                REPO, layers, cfg, entries, rel, graph
            )[1]
        ],
    )
    if problem:
        print(f"check_includes: {problem}", file=sys.stderr)
        return 2

    texts = {
        rel: (REPO / rel).read_text(errors="replace")
        for rel in scope
        if includes_scope.is_header(rel)
    }
    last = includes_order.Last.of(cfg.last, texts, graph)

    findings: list[str] = []
    for rel in files:
        findings += includes_rules.pragma_findings(
            rel, (REPO / rel).read_text(errors="replace").splitlines(), cfg.facades
        )

    done = 0
    lock = threading.Lock()

    def one(rel: str):
        nonlocal done
        result = (rel, *judge_file(REPO, layers, cfg, entries, rel, includers=graph))
        with lock:
            done += 1
            if len(files) > 50 and done % 100 == 0:
                print(f"check_includes: {done}/{len(files)}", file=sys.stderr)
        return result

    with ThreadPoolExecutor(max_workers=options.jobs) as pool:
        results = list(pool.map(one, files))

    edited: list[str] = []
    owed, to_fix = sort_outcomes(results, fix=options.fix, no_remove=options.no_remove)
    findings += owed

    def fix_one(item) -> tuple[str, int]:
        rel, outcome, remove = item
        language, judging, _ = includes_scope.judging_entries(
            REPO, layers, cfg, entries, rel, graph
        )
        kept = fix_file(REPO, rel, remove, outcome.insert, language, judging)
        return rel, len(kept)

    with ThreadPoolExecutor(max_workers=options.jobs) as pool:
        fixed = list(pool.map(fix_one, to_fix))
    edited += [rel for rel, _ in fixed]
    kept_total = sum(n for _, n in fixed)
    if kept_total:
        print(
            f"check_includes: kept {kept_total} removal(s) the compiler needs, each marked keep with its error",
            file=sys.stderr,
        )
    for rel in files:
        path = REPO / rel
        text = path.read_text(errors="replace")
        if options.fix:
            placed = last.place(rel, text)
            if placed != text:
                path.write_text(placed)
                if rel not in edited:
                    edited.append(rel)
        else:
            findings += last.findings(rel, text)
    includes_edit.format_files(REPO, edited)

    if edited:
        print(f"check_includes: edited {len(edited)} file(s)", file=sys.stderr)
    if findings:
        print("\n".join(findings))
        print(f"\ncheck_includes: {len(findings)} finding(s)", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
