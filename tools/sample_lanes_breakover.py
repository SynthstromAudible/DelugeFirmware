#!/usr/bin/env python3
"""The shaper slot's layout breakover, from `sample_lanes` bench runs.

Usage:
    tools/sample_lanes_breakover.py table RUN.json... [--n 128]
    tools/sample_lanes_breakover.py choice RUN.json... [--n 128]
    tools/sample_lanes_breakover.py batches

Each RUN.json is a dsp_bench.py run of one `sample_lanes` batch (docs/dev/device_benchmarking.md, section 5). Its
tone cases are named `sl_<warm|cold>_<kind>_<parts>_<voice|sample>`; a cold case's run also holds `sl_cold_sweep`,
the cache sweep alone, whose cycles and events per block come off each cold case's before the division. Costs are per
voice-sample: (cycles / k − sweep cycles / k) / (n · parts), and the same for l1d_refill and dc_stall.

`table` prints, per temperature and kind, one row per part count: each layout's cycles, the winner, each layout's
l1d_refill and dc_stall, and the breakover (the smallest part count at which voice lanes are cheaper, or "none").
`choice` prints `synth::fp::kShaperSampleLaned`'s initializer: a width (Mono 1 part, Poly2 2, Poly4 4) is sample-laned
when sample lanes are cheaper cold; when warm says otherwise the row's comment names the width. `batches` prints the
bench_image.py and dsp_bench.py commands for every batch, each with its own --out, as one run's output overwrites
another's of the same sha.

Exit codes: 0, or 2 for a run that cannot be read (a cold run without its sweep, a missing case).
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import NamedTuple

KINDS = ("fold", "fold2", "parabolic", "table", "crush", "drive")
PARTS = (1, 2, 3, 4, 5, 8)
TEMPERATURES = ("warm", "cold")
LAYOUTS = ("voice", "sample")
SWEEP = "sl_cold_sweep"
ESTATE = ".superpowers/estate/sample-lanes"

# kShaperSampleLaned's rows, in ShaperKind's order, and its widths: (column, parts, name).
KIND_ROWS = (
    ("None", None),
    ("Fold", "fold"),
    ("Fold2", "fold2"),
    ("Parabolic", "parabolic"),
    ("Table", "table"),
    ("Crush", "crush"),
    ("Drive", "drive"),
)
WIDTHS = ((1, "Mono"), (2, "Poly2"), (4, "Poly4"))

_NAME = re.compile(r"^sl_(warm|cold)_([a-z0-9]+)_(\d+)_(voice|sample)$")


class Cost(NamedTuple):
    """One case's cost per voice-sample."""

    cycles: float
    l1d_refill: float
    dc_stall: float


class RunError(Exception):
    """A run that cannot be read."""


def parse_case(name: str) -> tuple[str, str, int, str] | None:
    """(temperature, kind, parts, layout) of a tone case's name, or None for any other case."""
    m = _NAME.match(name)
    if m is None or m.group(2) not in KINDS:
        return None
    return m.group(1), m.group(2), int(m.group(3)), m.group(4)


def _per_block(r: dict) -> tuple[float, float, float]:
    k = r["k"]
    return r["cycles"] / k, r["l1d_refill"] / k, r["dc_stall"] / k


def load_costs(paths: list[str], n: int) -> dict[tuple[str, str, int, str], Cost]:
    """Every tone case's cost at block size @p n over @p paths, a cold case's less its own run's sweep."""
    costs: dict[tuple[str, str, int, str], Cost] = {}
    for path in paths:
        records = [
            r for r in json.loads(Path(path).read_text())["records"] if r["n"] == n
        ]
        sweeps = [r for r in records if r["case"] == SWEEP]
        sweep = _per_block(sweeps[0]) if sweeps else None
        for r in records:
            key = parse_case(r["case"])
            if key is None:
                continue
            temperature, _, parts, _ = key
            cycles, l1d, stall = _per_block(r)
            if temperature == "cold":
                if sweep is None:
                    raise RunError(
                        f"{path}: cold cases but no {SWEEP} at n={n} to subtract"
                    )
                cycles, l1d, stall = cycles - sweep[0], l1d - sweep[1], stall - sweep[2]
            samples = n * parts
            costs[key] = Cost(cycles / samples, l1d / samples, stall / samples)
    return costs


def winner(voice: float, sample: float) -> str:
    """The cheaper layout; a tie stays on voice lanes, today's."""
    return "sample" if sample < voice else "voice"


def breakover(pairs: dict[int, tuple[float, float]]) -> int | str:
    """The smallest part count whose (voice, sample) costs favour voice lanes, or "none"."""
    for parts in sorted(pairs):
        voice, sample = pairs[parts]
        if winner(voice, sample) == "voice":
            return parts
    return "none"


def _pairs(costs: dict, temperature: str, kind: str) -> dict[int, tuple[Cost, Cost]]:
    out = {}
    for parts in PARTS:
        voice = costs.get((temperature, kind, parts, "voice"))
        sample = costs.get((temperature, kind, parts, "sample"))
        if voice is not None and sample is not None:
            out[parts] = (voice, sample)
    return out


def table(costs: dict) -> str:
    lines = []
    for temperature in TEMPERATURES:
        for kind in KINDS:
            pairs = _pairs(costs, temperature, kind)
            if not pairs:
                continue
            over = breakover({p: (v.cycles, s.cycles) for p, (v, s) in pairs.items()})
            lines += [
                f"### {temperature} {kind}",
                "",
                (
                    "| parts | voice cyc | sample cyc | winner | voice l1d | voice stall | sample l1d | sample stall "
                    "| breakover |"
                ),
                "|---|---|---|---|---|---|---|---|---|",
            ]
            for parts, (v, s) in pairs.items():
                lines.append(
                    f"| {parts} | {v.cycles:.2f} | {s.cycles:.2f} | {winner(v.cycles, s.cycles)} | "
                    f"{v.l1d_refill:.2f} | {v.dc_stall:.2f} | {s.l1d_refill:.2f} | {s.dc_stall:.2f} | {over} |"
                )
            lines.append("")
    return "\n".join(lines)


def _sample_laned(costs: dict, temperature: str, kind: str, parts: int) -> bool | None:
    voice = costs.get((temperature, kind, parts, "voice"))
    sample = costs.get((temperature, kind, parts, "sample"))
    if voice is None or sample is None:
        return None
    return winner(voice.cycles, sample.cycles) == "sample"


def choice(costs: dict) -> str:
    lines = []
    for name, kind in KIND_ROWS:
        if kind is None:
            lines.append("{false, false, false}, // None: nothing to step")
            continue
        flags = []
        disagree = []
        for parts, width in WIDTHS:
            cold = _sample_laned(costs, "cold", kind, parts)
            if cold is None:
                raise RunError(
                    f"no cold voice and sample pair for {kind} at {parts} parts"
                )
            warm = _sample_laned(costs, "warm", kind, parts)
            if warm is not None and warm != cold:
                disagree.append(width)
            flags.append("true" if cold else "false")
        row = ("{" + ", ".join(flags) + "},").ljust(22)
        comment = f" // {name}" + (
            f" (warm disagrees: {', '.join(disagree)})" if disagree else ""
        )
        lines.append(row + comment)
    return "\n".join(lines)


def batches() -> str:
    lines = []
    image = "tools/bench_image.py --define DELUGE_DSP_BENCH=ON --define DELUGE_DSP_BENCH_CASES=sample_lanes"
    for kind in KINDS:
        lines.append(f"# warm {kind}")
        lines.append(
            f"{image} --define DELUGE_DSP_BENCH_ONLY=sl_warm_{kind}_ --out {ESTATE}/warm-{kind}.elf"
        )
        lines.append(
            f"tools/dsp_bench.py --elf {ESTATE}/warm-{kind}.elf --out {ESTATE}/warm-{kind}"
        )
    for kind in KINDS:
        skip = ",".join(f"sl_cold_{other}_" for other in KINDS if other != kind)
        lines.append(f"# cold {kind}, with the sweep")
        lines.append(
            f"{image} --define DELUGE_DSP_BENCH_ONLY=sl_cold_ --define DELUGE_DSP_BENCH_SKIP={skip} "
            f"--out {ESTATE}/cold-{kind}.elf"
        )
        lines.append(
            f"tools/dsp_bench.py --elf {ESTATE}/cold-{kind}.elf --out {ESTATE}/cold-{kind}"
        )
    lines.append("# the placement cases")
    lines.append(
        f"{image} --define DELUGE_DSP_BENCH_ONLY=sl_kernel_ --out {ESTATE}/kernels.elf"
    )
    lines.append(
        f"tools/dsp_bench.py --elf {ESTATE}/kernels.elf --out {ESTATE}/kernels"
    )
    lines.append(
        "# then reset the cache: ./dbt configure -DDELUGE_DSP_BENCH=OFF -DDELUGE_DSP_BENCH_ONLY= "
        "-DDELUGE_DSP_BENCH_SKIP= -DDELUGE_DSP_BENCH_CASES=kernels"
    )
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="command", required=True)
    for name in ("table", "choice"):
        p = sub.add_parser(name)
        p.add_argument("runs", nargs="+")
        p.add_argument("--n", type=int, default=128)
    sub.add_parser("batches")
    args = ap.parse_args(argv)
    if args.command == "batches":
        print(batches())
        return 0
    try:
        costs = load_costs(args.runs, args.n)
        print(table(costs) if args.command == "table" else choice(costs))
    except RunError as e:
        print(f"sample_lanes_breakover: {e}", file=sys.stderr)
        sys.exit(2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
