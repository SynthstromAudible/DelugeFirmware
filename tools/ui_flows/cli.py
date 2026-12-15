"""The ui_flows command line (tools/ui_flows.py).

    ui_flows.py run --backend host|emu|device --build BUILD --out DIR [-j N] [--store DIR] FLOW_OR_DIR...
    ui_flows.py compare --a DIR --b DIR --out DIR [--cross-backend]
    ui_flows.py compare --backend B --a BUILD --b BUILD --out DIR [-j N] [--store DIR] FLOW_OR_DIR...
    ui_flows.py compare --a-backend B1 --b-backend B2 --build BUILD --out DIR [-j N] [--store DIR] FLOW_OR_DIR...
    ui_flows.py worktree REV [-j N] [--store DIR]

`run` plays every flow (a directory stands for its `*.txt`) once per card its header names, writing each leg's
snapshots to DIR/<leg>/ in the text form (ui_flows/snapshot.py); BUILD is a golden_vt_render binary for the host
backend and a firmware ELF for the emulator and the device. `compare` compares two runs already made, or makes them
first into DIR/a and DIR/b: two builds on one backend, or one build on two backends (which compares windows across
backends, `--cross-backend`). Its last line is `UI-FLOWS legs=<n> snapshots=<m> differ=<k>`, and every differing
snapshot is in DIR/diff.txt. `worktree` builds golden_vt_render at REV and prints its path last.

Exit codes: `run` 0, or 2 when a leg failed; `compare` 0 when every snapshot is the same, 1 when one differs, 2 when a
leg failed.
"""

from __future__ import annotations

import argparse
from pathlib import Path

from ui_flows import REPO
from ui_flows import compare as cmp
from ui_flows.backends import host
from ui_flows.flow import unique_scripts

BACKENDS = ("host", "emu", "device")


def parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        prog="ui_flows.py", description=__doc__.split("\n\n")[0]
    )
    sub = ap.add_subparsers(dest="command", required=True)

    def common(p: argparse.ArgumentParser) -> None:
        p.add_argument(
            "--out",
            type=Path,
            required=True,
            help="where the run or the comparison goes",
        )
        p.add_argument("-j", type=int, default=8, help="legs run at once")
        p.add_argument(
            "--store",
            type=Path,
            default=REPO / ".superpowers",
            help="the card cache, base worktrees and base binaries",
        )
        p.add_argument("flows", nargs="*", type=Path)

    run = sub.add_parser("run", help="play flows on one backend")
    run.add_argument("--backend", choices=BACKENDS, required=True)
    run.add_argument("--build", type=Path, required=True)
    common(run)

    compare = sub.add_parser(
        "compare", help="compare two runs, or make them and compare them"
    )
    compare.add_argument("--a", help="a run's directory, or with --backend a build")
    compare.add_argument("--b", help="a run's directory, or with --backend a build")
    compare.add_argument(
        "--backend",
        choices=BACKENDS,
        help="run --a and --b, two builds, on this backend",
    )
    compare.add_argument(
        "--a-backend", choices=BACKENDS, help="run --build on this backend as a"
    )
    compare.add_argument(
        "--b-backend", choices=BACKENDS, help="run --build on this backend as b"
    )
    compare.add_argument("--build", type=Path, help="the build both backends run")
    compare.add_argument(
        "--cross-backend",
        action="store_true",
        help="the two runs come from different backends",
    )
    common(compare)

    worktree = sub.add_parser(
        "worktree", help="build golden_vt_render at a revision and print its path"
    )
    worktree.add_argument("rev")
    worktree.add_argument("-j", type=int, default=8, help="build jobs")
    worktree.add_argument("--store", type=Path, default=REPO / ".superpowers")
    return ap


def run_backend(
    backend: str, build: Path, flows: list[Path], out: Path, jobs: int, store: Path
) -> int:
    """Plays @flows on @backend; the number of failed legs."""
    scripts = unique_scripts(flows)
    if backend == "host":
        return host.run(build, scripts, out, jobs, store)
    raise SystemExit(f"the {backend} backend is not available")


def main(argv: list[str] | None = None) -> int:
    ap = parser()
    a = ap.parse_args(argv)
    store = a.store.resolve()
    if a.command == "worktree":
        print(host.build_worktree(a.rev, a.j, store))
        return 0
    if a.command == "run":
        if not a.flows:
            ap.error("run needs at least one flow")
        return 2 if run_backend(a.backend, a.build, a.flows, a.out, a.j, store) else 0

    out = a.out.resolve()
    if a.a_backend or a.b_backend:
        if (
            not (a.a_backend and a.b_backend and a.build and a.flows)
            or a.a
            or a.b
            or a.backend
        ):
            ap.error(
                "--a-backend and --b-backend take --build and flows, not --a, --b or --backend"
            )
        failed = run_backend(a.a_backend, a.build, a.flows, out / "a", a.j, store)
        failed += run_backend(a.b_backend, a.build, a.flows, out / "b", a.j, store)
        runs, cross = (out / "a", out / "b"), a.a_backend != a.b_backend
    elif a.backend:
        if not (a.a and a.b and a.flows):
            ap.error("--backend takes two builds, --a and --b, and flows")
        failed = run_backend(a.backend, Path(a.a), a.flows, out / "a", a.j, store)
        failed += run_backend(a.backend, Path(a.b), a.flows, out / "b", a.j, store)
        runs, cross = (out / "a", out / "b"), False
    else:
        if not (a.a and a.b) or a.flows:
            ap.error(
                "comparing two runs takes --a and --b, their directories, and no flows"
            )
        failed, runs, cross = 0, (Path(a.a), Path(a.b)), a.cross_backend
    differ = cmp.compare_runs(*runs, out, cross_backend=cross)
    if failed:
        return 2
    return 1 if differ else 0
