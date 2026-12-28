#!/usr/bin/env python3
"""The shaper slot's layout breakover, from `sample_lanes` bench runs.

Usage:
    tools/sample_lanes_breakover.py table RUN.json... [--n 128]
    tools/sample_lanes_breakover.py choice RUN.json... [--n 128]
    tools/sample_lanes_breakover.py batches
    tools/sample_lanes_breakover.py look-ahead RUN.json... [--n 128]
    tools/sample_lanes_breakover.py look-ahead-batches

Each RUN.json is a dsp_bench.py run of one `sample_lanes` batch (docs/dev/device_benchmarking.md, section 5). Its
tone cases are named `sl_<warm|cold>_<kind>_<parts>_<voice|sample>`; a cold case's run also holds `sl_cold_sweep`,
the cache sweep alone, whose cycles and events per block come off each cold case's before the division. Costs are per
voice-sample: (cycles / k − sweep cycles / k) / (n · parts), and the same for l1d_refill and dc_stall.

`table` prints, per temperature and kind, one row per part count: each layout's cycles, the winner, each layout's
l1d_refill and dc_stall, and the breakover (the smallest part count at which voice lanes are cheaper, or "none").
`choice` prints `instruments::modern::audio::pool::kShaperSampleLaned`'s initializer: a width (Mono 1 part, Poly2 2, Poly4 4) is sample-laned
when sample lanes are cheaper cold; when warm says otherwise the row's comment names the width. `batches` prints the
bench_image.py and dsp_bench.py commands for every batch, each with its own --out, as one run's output overwrites
another's of the same sha.

`look-ahead` reads `look_ahead` runs (cases `la_<warm|cold>_<blep|warp|wfm|res>_<exact|ahead>`, `la_cold_sweep`
and `la_split_<blep|warp>_<parts>`), every round of each batch: per voice, its Mono bank's cycles per sample exact
and ahead, warm and cold (cold less its run's sweep), each the mean over the rounds ± half their spread, the l1d_refill
and dc_stall, and the decision (on where the cold ahead mean is cheaper than the cold exact one),
then a comment line for its kChainLooksAhead switch; then the splits per voice-sample. `look-ahead-batches` prints its
three batches' commands.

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


LA_VOICES = ("blep", "warp", "wfm", "res")
LA_FORMS = ("exact", "ahead")
LA_SWEEP = "la_cold_sweep"
LA_ESTATE = ".superpowers/estate/look-ahead"
_LA_NAME = re.compile(r"^la_(warm|cold)_(blep|warp|wfm|res)_(exact|ahead)$")
_LA_SPLIT = re.compile(r"^la_split_(blep|warp)_(\d+)$")


def parse_look_ahead(name: str) -> tuple[str, str, str] | None:
    """(temperature, voice, form) of a look_ahead Mono case's name, or None."""
    m = _LA_NAME.match(name)
    return None if m is None else (m.group(1), m.group(2), m.group(3))


def parse_split(name: str) -> tuple[str, int] | None:
    """(voice, parts) of a look_ahead split case's name, or None."""
    m = _LA_SPLIT.match(name)
    return None if m is None else (m.group(1), int(m.group(2)))


class RoundsCost(NamedTuple):
    """One case's cost per (voice-)sample over the rounds: the means, and half the spread of the cycles."""

    cycles: float
    l1d_refill: float
    dc_stall: float
    spread: float


def _over_rounds(rounds: list[Cost]) -> RoundsCost:
    def mean(xs: list[float]) -> float:
        return sum(xs) / len(xs)

    cycles = [c.cycles for c in rounds]
    return RoundsCost(
        mean(cycles),
        mean([c.l1d_refill for c in rounds]),
        mean([c.dc_stall for c in rounds]),
        (max(cycles) - min(cycles)) / 2,
    )


def load_look_ahead(
    paths: list[str], n: int
) -> tuple[dict[tuple[str, str, str], RoundsCost], dict[tuple[str, int], RoundsCost]]:
    """Every look_ahead Mono case's cost per sample (a cold case's less its own run's sweep) and every split's per
    voice-sample, at block size @p n: each case's rounds (one per run in @p paths that holds it) averaged, as the
    cold rounds disagree by more than the forms differ."""
    costs: dict[tuple[str, str, str], list[Cost]] = {}
    splits: dict[tuple[str, int], list[Cost]] = {}
    for path in paths:
        records = [
            r for r in json.loads(Path(path).read_text())["records"] if r["n"] == n
        ]
        sweeps = [r for r in records if r["case"] == LA_SWEEP]
        sweep = _per_block(sweeps[0]) if sweeps else None
        for r in records:
            cycles, l1d, stall = _per_block(r)
            if (key := parse_look_ahead(r["case"])) is not None:
                if key[0] == "cold":
                    if sweep is None:
                        raise RunError(
                            f"{path}: cold cases but no {LA_SWEEP} at n={n} to subtract"
                        )
                    cycles, l1d, stall = (
                        cycles - sweep[0],
                        l1d - sweep[1],
                        stall - sweep[2],
                    )
                costs.setdefault(key, []).append(Cost(cycles / n, l1d / n, stall / n))
            elif (split := parse_split(r["case"])) is not None:
                samples = n * split[1]
                splits.setdefault(split, []).append(
                    Cost(cycles / samples, l1d / samples, stall / samples)
                )
    return (
        {k: _over_rounds(v) for k, v in costs.items()},
        {k: _over_rounds(v) for k, v in splits.items()},
    )


def look_ahead_decision(costs: dict, voice: str) -> str:
    """ "on" where the cold look-ahead Mono bank is cheaper than the cold exact one (the means over the rounds), "off"
    where not, "?" unmeasured."""
    exact = costs.get(("cold", voice, "exact"))
    ahead = costs.get(("cold", voice, "ahead"))
    if exact is None or ahead is None:
        return "?"
    return "on" if ahead.cycles < exact.cycles else "off"


def look_ahead_table(costs: dict, splits: dict) -> str:
    def fmt(c: RoundsCost | None) -> str:
        if c is None:
            return "-"
        return f"{c.cycles:.2f} ± {c.spread:.2f} ({c.l1d_refill:.3f}/{c.dc_stall:.2f})"

    lines = [
        "cycles per sample: the mean over the rounds ± half their spread (l1d_refill/dc_stall per sample)",
        "voice | warm exact | warm ahead | cold exact | cold ahead | look-ahead",
    ]
    for voice in LA_VOICES:
        cells = [fmt(costs.get((t, voice, f))) for t in TEMPERATURES for f in LA_FORMS]
        lines.append(
            f"{voice} | "
            + " | ".join(cells)
            + f" | {look_ahead_decision(costs, voice)}"
        )
    lines.append("")
    for voice in LA_VOICES:
        got = [costs.get((t, voice, f)) for t in ("cold", "warm") for f in LA_FORMS]
        if all(c is not None for c in got):
            ce, ca, we, wa = (c.cycles for c in got)
            lines.append(
                f"// {voice}: cold {ce:.2f} exact, {ca:.2f} ahead; warm {we:.2f}, {wa:.2f} cycles per sample"
            )
    if splits:
        lines.append("")
        lines.append("split: voice parts | cycles per voice-sample")
        for (voice, parts), c in sorted(splits.items()):
            lines.append(f"{voice} {parts} | {fmt(c)}")
    return "\n".join(lines)


def look_ahead_batches() -> str:
    image = "tools/bench_image.py --define DELUGE_DSP_BENCH=ON --define DELUGE_DSP_BENCH_CASES=look_ahead"
    lines = []
    for batch in ("warm", "cold", "split"):
        lines.append(f"# {batch}" + (", with the sweep" if batch == "cold" else ""))
        lines.append(
            f"{image} --define DELUGE_DSP_BENCH_ONLY=la_{batch}_ --define DELUGE_DSP_BENCH_SKIP= "
            f"--out {LA_ESTATE}/{batch}.elf"
        )
        lines.append(
            f"tools/dsp_bench.py --elf {LA_ESTATE}/{batch}.elf --out {LA_ESTATE}/{batch}"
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
    p = sub.add_parser("look-ahead")
    p.add_argument("runs", nargs="+")
    p.add_argument("--n", type=int, default=128)
    sub.add_parser("look-ahead-batches")
    args = ap.parse_args(argv)
    if args.command == "batches":
        print(batches())
        return 0
    if args.command == "look-ahead-batches":
        print(look_ahead_batches())
        return 0
    try:
        if args.command == "look-ahead":
            print(look_ahead_table(*load_look_ahead(args.runs, args.n)))
            return 0
        costs = load_costs(args.runs, args.n)
        print(table(costs) if args.command == "table" else choice(costs))
    except RunError as e:
        print(f"sample_lanes_breakover: {e}", file=sys.stderr)
        sys.exit(2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
