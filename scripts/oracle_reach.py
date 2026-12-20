#!/usr/bin/env python3
"""What the scene specs reach of the code that outlives the shell-root flip, with and without the oracle examples.

`run` builds the coverage tree the reach record uses (scripts/tasks/test_builds.py golden-vt-render-cov), plays every
scene spec file once into its own profile, and exports line and branch coverage of the measured files: src/ui and the
shell_host adapters that move to src/app/ports. `gap` lists the lines and branch sides one run covered and another did
not, naming for each the spec files whose own profile covered it.

    oracle_reach.py run --out DIR [--no-build]
    oracle_reach.py gap A_DIR B_DIR --out FILE
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / "build/coverage/target/harness/golden_vt_render"
FIXTURE_CARD = "tests/fixtures/card"
SHELL_HOST = "src/deluge/gui/ui/shell_host/"
# The shell_host files the flip deletes rather than moves: what they reach does not outlive it.
KEEP_A = {
    SHELL_HOST + n
    for n in (
        "guest_scenes.cpp",
        "guest_scenes.h",
        "root_views.cpp",
        "root_views.h",
        "view_actions.cpp",
        "view_actions.h",
        "performance_root.cpp",
        "performance_root.h",
        "load_browsers.cpp",
        "save_browsers.cpp",
        "song_browsers.cpp",
        "song_menus.cpp",
        "host_ports.h",
        "ports.cpp",
    )
}

# file -> (covered lines, covered branch sides as (line, column, taken_true))
Coverage = dict[str, tuple[set[int], set[tuple[int, int, bool]]]]


def _relative(path: str) -> str:
    p = path.replace("\\", "/")
    i = p.find("src/")
    return p[i:] if i >= 0 else p


def measured(path: str) -> bool:
    """Whether a source file's coverage counts: src/ui, and the shell_host adapters the flip keeps."""
    p = _relative(path)
    if p.startswith("src/ui/"):
        return True
    return p.startswith(SHELL_HOST) and p not in KEEP_A


def covered(export: dict) -> Coverage:
    """The measured files' covered lines and branch sides in an `llvm-cov export` document."""
    out: Coverage = {}
    for data in export["data"]:
        for f in data["files"]:
            if not measured(f["filename"]):
                continue
            key = _relative(f["filename"])
            # segment: [line, column, count, has_count, is_region_entry, is_gap_region]
            lines = {
                s[0]
                for s in f.get("segments", [])
                if s[3] and s[4] and not s[5] and s[2] > 0
            }
            # branch: [line, column, end_line, end_column, true_count, false_count, file_id, expanded_file_id, kind]
            sides = set()
            for b in f.get("branches", []):
                if b[4] > 0:
                    sides.add((b[0], b[1], True))
                if b[5] > 0:
                    sides.add((b[0], b[1], False))
            old_lines, old_sides = out.get(key, (set(), set()))
            out[key] = (old_lines | lines, old_sides | sides)
    return out


def gap(a: Coverage, b: Coverage) -> Coverage:
    """What `a` covers and `b` does not, files with nothing left out."""
    out: Coverage = {}
    for name, (lines, sides) in a.items():
        b_lines, b_sides = b.get(name, (set(), set()))
        g = (lines - b_lines, sides - b_sides)
        if g[0] or g[1]:
            out[name] = g
    return out


def cards(root: Path) -> dict[str, str]:
    """The scenes spec cards table: spec id -> card (a path or `none`)."""
    table = {}
    for line in (
        (root / "tests/integration/checks/scenes_spec_cards.txt")
        .read_text()
        .splitlines()
    ):
        line = line.strip()
        if line and not line.startswith("#"):
            spec_id, card = line.split()
            table[spec_id] = card
    return table


def _tool(name: str) -> str:
    sys.path.insert(0, str(ROOT / "scripts/tasks"))
    import llvm_root

    return str(llvm_root.host_tool(name))


def _spec_ids(env: dict[str, str]) -> list[str]:
    run = subprocess.run(
        [str(BINARY)],
        cwd=ROOT,
        env={
            **env,
            "GOLDEN_SCENARIO": "scenes_spec",
            "SCENES_SPEC": "--list",
            "LLVM_PROFILE_FILE": os.devnull,
        },
        capture_output=True,
        text=True,
        errors="replace",
        timeout=120,
        check=True,
    )
    ids = [
        ln.split("SCENES-SPEC-ID ", 1)[1].strip()
        for ln in run.stdout.splitlines()
        if "SCENES-SPEC-ID " in ln
    ]
    return [i for i in ids if not i.startswith("selftest/")]


def _export(profdata: Path, out: Path) -> None:
    with out.open("w") as f:
        subprocess.run(
            [
                _tool("llvm-cov"),
                "export",
                "-skip-expansions",
                f"-instr-profile={profdata}",
                str(BINARY),
            ],
            stdout=f,
            check=True,
        )
    whole = json.loads(out.read_text())
    for data in whole["data"]:
        data["files"] = [x for x in data["files"] if measured(x["filename"])]
        data.pop("functions", None)
    out.write_text(json.dumps(whole))


def cmd_run(args) -> int:
    out = Path(args.out).resolve()
    if not args.no_build:
        subprocess.run(
            [
                sys.executable,
                "scripts/tasks/test_builds.py",
                "build",
                "golden-vt-render-cov",
            ],
            cwd=ROOT,
            check=True,
        )
    env = dict(os.environ)
    table = cards(ROOT)
    profdata = _tool("llvm-profdata")
    failed = []
    for spec_id in _spec_ids(env):
        raw = out / "profraw" / spec_id
        raw.mkdir(parents=True, exist_ok=True)
        run = subprocess.run(
            [str(BINARY)],
            cwd=ROOT,
            env={
                **env,
                "GOLDEN_SCENARIO": "scenes_spec",
                "SCENES_SPEC": spec_id,
                "SCENES_SPEC_CARD": table.get(spec_id, FIXTURE_CARD),
                "LLVM_PROFILE_FILE": str(raw / "cov-%c%8m.profraw"),
            },
            capture_output=True,
            text=True,
            errors="replace",
            timeout=300,
            check=False,
        )
        if run.returncode != 0 or "SCENES-SPEC-RESULT failures=0" not in run.stdout:
            failed.append(spec_id)
        merged = out / "spec" / f"{spec_id}.profdata"
        merged.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            [
                profdata,
                "merge",
                "-sparse",
                "-o",
                str(merged),
                *map(str, raw.glob("*.profraw")),
            ],
            check=True,
        )
        # Raw continuous-mode profiles are each the size of the counters; the merged profile holds the same counts.
        shutil.rmtree(raw)
        _export(merged, out / "spec" / f"{spec_id}.json")
        print(f"{spec_id}: {'FAIL' if spec_id in failed else 'ok'}", flush=True)
    shutil.rmtree(out / "profraw", ignore_errors=True)
    every = sorted(map(str, (out / "spec").rglob("*.profdata")))
    subprocess.run(
        [profdata, "merge", "-sparse", "-o", str(out / "all.profdata"), *every],
        check=True,
    )
    _export(out / "all.profdata", out / "coverage.json")
    (out / "failed.txt").write_text("".join(f"{s}\n" for s in failed))
    print(f"{len(every)} spec files, {len(failed)} failed")
    return 1 if failed else 0


def _load(path: Path) -> Coverage:
    return covered(json.loads(path.read_text()))


def cmd_gap(args) -> int:
    a_dir, b_dir = Path(args.a), Path(args.b)
    g = gap(_load(a_dir / "coverage.json"), _load(b_dir / "coverage.json"))
    per_spec = {
        p.relative_to(a_dir / "spec").with_suffix("").as_posix(): _load(p)
        for p in (a_dir / "spec").rglob("*.json")
    }

    def who(name: str, item, is_line: bool) -> str:
        hits = sorted(
            s
            for s, c in per_spec.items()
            if item in c.get(name, (set(), set()))[0 if is_line else 1]
        )
        return ", ".join(hits) or "?"

    lines_out = ["# Coverage gap", "", f"A: {a_dir}", f"B: {b_dir}", ""]
    total = 0
    for name in sorted(g):
        lines, sides = g[name]
        lines_out.append(f"## {name}")
        lines_out.append("")
        for ln in sorted(lines):
            lines_out.append(f"- line {ln}: {who(name, ln, True)}")
        for side in sorted(sides):
            lines_out.append(
                f"- branch {side[0]}:{side[1]} {'true' if side[2] else 'false'}: {who(name, side, False)}"
            )
        lines_out.append("")
        total += len(lines) + len(sides)
    lines_out.insert(4, f"{total} items in {len(g)} files")
    Path(args.out).write_text("\n".join(lines_out) + "\n")
    print(f"{total} items in {len(g)} files -> {args.out}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = parser.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run", help="measure every scene spec file's coverage")
    r.add_argument("--out", required=True)
    r.add_argument("--no-build", action="store_true")
    r.set_defaults(func=cmd_run)
    g = sub.add_parser("gap", help="what run A covers and run B does not")
    g.add_argument("a")
    g.add_argument("b")
    g.add_argument("--out", required=True)
    g.set_defaults(func=cmd_gap)
    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
