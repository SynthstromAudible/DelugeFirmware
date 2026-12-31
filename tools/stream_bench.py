#!/usr/bin/env python3
"""Run the streaming benchmark build, capture its STREAM-BENCH events over RTT and tabulate them.

Usage:
    tools/stream_bench.py [--elf build/RelWithDebInfo/deluge.elf] [--timeout 180]
                          [--out .superpowers/estate/bench] [--from-capture FILE]
                          [--select IP=HOST]

The ELF is built with `./dbt configure -DDELUGE_STREAM_BENCH=ON -DDELUGE_LOG_FLOOR=trace` (tools/bench_image.py
does both; and the songs it plays with
-DDELUGE_STREAM_BENCH_SONG_A=... / _B=..., paths as on the card). The image boots the app, loads the
first song, and measures three phases: `idle` (loaded, stopped), `steady` (playing) and
`load-while-playing` (the second song loaded while the first plays). src/deluge/bench/stream_bench.h
documents the events (tools/device_events.py lists the fields read here); this script runs
deluge_jlink.py until the STREAM-BENCH-DONE event, failing on a panic, with the `audio_timing` channel at trace (the
platform's render and USB audio stats, which tools/audio_timing.py reads from the saved events), and reads the events
from its --json result. --from-capture parses a saved capture (JSONL, one event per line) instead.

Lines the firmware still writes as text, or as Rust log messages, of the form `TAG key=value ...` with
TAG in capitals and dashes (SD-PHASE, LOADER-OPEN), are kept by tag with their numeric
values, as are named events from elsewhere (LOAD-STAGE, LOAD-BEGIN).

Each histogram is log2: bucket 0 holds 0, bucket i holds [2^(i-1), 2^i) of its unit. The table gives
each metric's count, mean and max as the device measured them, and p50/p90/p99 as the upper edge of
the bucket the percentile falls in (or the max, if that is less), all in ms (frames are converted at
44.1 kHz).

Output, in --out: stream-<YYYY-MM-DD>-<git short sha>.md (the tables) and .json (the parsed records
and the run's metadata), and the events as .events.jsonl, kept even for an incomplete run so they can
be re-read with --from-capture. Re-running on the same sha overwrites. No tables are written for a run
without `STREAM-BENCH-DONE`.

Exit codes:
    0  success
    2  incomplete or malformed capture (nothing written)
    3  the probe script failed (its own exit code is in the message)
    4  the run completed but reported failures (STREAM-BENCH-FAIL events; the tables are written)
"""

import argparse
import datetime
import json
import re
import shlex
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TOOLS = REPO / "tools"
sys.path.insert(0, str(TOOLS))
import deluge_events
import rig_lock

EXIT_INCOMPLETE = 2
EXIT_PROBE = 3
EXIT_FAILED = 4

SAMPLE_RATE = 44_100
PHASES = ("idle", "steady", "load-while-playing")
METRICS = (
    "queue_wait",
    "fill",
    "wake",
    "pop",
    "begin",
    "fs_wait",
    "read",
    "read_meta",
    "read_data",
    "finish",
    "gap",
    "interaction_fs_wait",
    "interaction_fs_hold",
)
TIERS = ("interaction", "storage", "audio")

SCANS = ("resident", "ptr", "free", "evict")
# A text line (or Rust log message) from elsewhere in the firmware, `TAG key=value ...` with TAG in capitals and
# dashes (SD-PHASE, LOADER-OPEN): every occurrence's numeric values are kept by tag.
LOG_RE = re.compile(
    r"(?<![\w-])(?P<tag>[A-Z][A-Z0-9]*(?:-[A-Z0-9]+)+) (?P<rest>\w+=\S+(?: \w+=\S+)*)"
)
KV_RE = re.compile(r"(\w+)=(-?\d+(?:\.\d+)?)(?=\s|$)")


def numeric_fields(text: str) -> dict[str, float]:
    """The `key=number` pairs in `text`; other pairs (a path, a flag word) are left out."""
    return {k: float(v) if "." in v else int(v) for k, v in KV_RE.findall(text)}


def to_ms(value: float, unit: str) -> float:
    """A duration in `unit` (us or frames), in ms."""
    if unit == "frames":
        return value * 1000.0 / SAMPLE_RATE
    return value / 1000.0


def bucket_upper(i: int) -> int:
    """The exclusive upper edge of log2 bucket i: 1 for bucket 0, 2^i otherwise."""
    return 1 if i == 0 else 1 << i


def percentile(buckets: list[int], q: float) -> int | None:
    """The upper edge of the bucket holding the q-th quantile, or None for an empty histogram."""
    total = sum(buckets)
    if total == 0:
        return None
    want = q * total
    seen = 0
    for i, count in enumerate(buckets):
        seen += count
        if seen >= want:
            return bucket_upper(i)
    return bucket_upper(len(buckets) - 1)


def numbers(fields: dict) -> dict:
    """The numeric values of an event's fields; a text or flag is left out."""
    return {
        k: v
        for k, v in fields.items()
        if isinstance(v, int | float) and not isinstance(v, bool)
    }


def parse_capture(events: list[dict]) -> dict:
    """The run's records, keyed by phase, plus its songs, failures and whether it finished."""
    run: dict = {
        "phases": {},
        "loaded": [],
        "failures": [],
        "done": None,
        "songs": None,
        "armed_ms": None,
        "armed": {},
        "load_phases": [],
        "logs": {},
    }
    previous_was_loadphase = False

    def phase(name: str) -> dict:
        return run["phases"].setdefault(name, {"hist": {}, "jobs": []})

    def keep(tag: str, fields: dict) -> None:
        # The load the values belong to: a song's LOADED event ends its load.
        run.setdefault("load_logs", {}).setdefault(
            str(len(run["loaded"]) + 1), {}
        ).setdefault(tag, []).append(fields)
        run["logs"].setdefault(tag, []).append(fields)

    run["lost"] = deluge_events.lost(events)
    for event in events:
        name = deluge_events.event_name(event)
        f = event.get("fields", {}) if event.get("kind") == "log" else {}
        if event.get("kind") != "log":
            # Only the bench's own events end a run of LOADPHASE events: a Rust record or a heartbeat between them is
            # not a new load.
            if event.get("kind") in ("text", "rust-log") and (
                m := LOG_RE.search(event.get("text", ""))
            ):
                keep(m["tag"], numeric_fields(m["rest"]))
            continue
        if name == "STREAM-BENCH-LOADPHASE":
            # A run of LOADPHASE events is one load's phases.
            if not previous_was_loadphase:
                run["load_phases"].append({})
            run["load_phases"][-1][f["phase"]] = {
                k: f[k] for k in ("steps", "step_ms", "span_ms")
            }
            previous_was_loadphase = True
            continue
        previous_was_loadphase = False
        if name == "STREAM-BENCH-PHASE":
            phase(f["phase"]).update(
                ms=f["ms"],
                underrun_wait=f["underrun_wait"],
                underrun_unassign=f["underrun_unassign"],
                depth_mean=f["depth_mean_x100"] / 100.0,
                depth_max=f["depth_max"],
            )
        elif name == "STREAM-BENCH-HIST":
            phase(f["phase"])["hist"][f["metric"]] = {
                "unit": f["unit"],
                "n": f["n"],
                "mean": f["mean"],
                "max": f["max"],
                "buckets": [],
            }
        elif name == "STREAM-BENCH-BUCKET":
            hist = phase(f["phase"])["hist"].get(f["metric"])
            if hist is not None:
                buckets = hist["buckets"]
                buckets.extend([0] * (f["i"] + 1 - len(buckets)))
                buckets[f["i"]] = f["count"]
        elif name == "STREAM-BENCH-SCANS":
            phase(f["phase"])["scans"] = {
                k: {"calls": f[f"{k}_calls"], "slots": f[f"{k}_slots"]} for k in SCANS
            }
        elif name == "STREAM-BENCH-CARD":
            phase(f["phase"])["card"] = {
                k: f[k] for k in ("meta_sectors", "data_calls", "data_sectors")
            }
        elif name == "STREAM-BENCH-FS":
            phase(f["phase"])["fs"] = {
                t: {"long_waits": f[f"long_waits_{t}"], "max_us": f[f"max_us_{t}"]}
                for t in TIERS
            }
        elif name == "STREAM-BENCH-JOB":
            phase(f["phase"])["jobs"].append(
                {"name": f["name"], "max_us": f["max_us"], "runs": f["runs"]}
            )
        elif name == "STREAM-BENCH-LOADED":
            run["loaded"].append({"song": f["song"], "ok": bool(f["ok"])})
        elif name == "STREAM-BENCH-BEGIN":
            run["songs"] = [f["first"], f["second"]]
        elif name == "STREAM-BENCH-FAIL":
            run["failures"].append(event["text"].removeprefix(name).strip())
        elif name == "STREAM-BENCH-DONE":
            run["done"] = f["failures"]
        elif name == "STREAM-BENCH-ARMED":
            run["armed_ms"] = f["ms"]
            run["armed"] = {
                k: v
                for k, v in f.items()
                if k != "ms" and isinstance(v, int | float) and not isinstance(v, bool)
            }
        elif name == "STREAM-BENCH-PHASE-START":
            pass  # A bound for tools/audio_timing.py's stats; it has no numbers.
        elif name and name.startswith("STREAM-BENCH-") and "phase" in f:
            # Any other per-phase event: its numeric values are kept by tag.
            tag = name.removeprefix("STREAM-BENCH-")
            phase(f["phase"]).setdefault("lines", {})[tag] = numbers(f)
        elif name and "-" in name and not name.startswith("STREAM-BENCH-") and f:
            keep(name, numbers(f))
    return run


def fmt_ms(value: float | None) -> str:
    return "-" if value is None else f"{value:.2f}"


def render(run: dict) -> str:
    """The run as Markdown: a summary per phase, its histograms, filesystem waits and slowest jobs."""
    out: list[str] = []
    if run["songs"]:
        out.append(
            f"Songs: `{run['songs'][0]}`, then `{run['songs'][1]}` while playing.\n"
        )
    for loaded in run["loaded"]:
        out.append(
            f"- loaded `{loaded['song']}` ({'ok' if loaded['ok'] else 'FAILED'})"
        )
    if run["loaded"]:
        out.append("")
    for f in run["failures"]:
        out.append(f"**FAIL**: {f}")
    if run["failures"]:
        out.append("")
    if run["armed_ms"] is not None:
        out.append(f"The second song armed after {run['armed_ms'] / 1000:.2f} s.\n")
    for i, phases in enumerate(run["load_phases"], 1):
        out.append(f"| load {i} phase | steps | in steps ms | span ms |")
        out.append("|---|---:|---:|---:|")
        for name, t in phases.items():
            out.append(f"| {name} | {t['steps']} | {t['step_ms']} | {t['span_ms']} |")
        out.append("")
    for name in [p for p in PHASES if p in run["phases"]] + [
        p for p in run["phases"] if p not in PHASES
    ]:
        p = run["phases"][name]
        out.append(f"## {name}\n")
        if "ms" in p:
            out.append(
                f"{p['ms'] / 1000:.1f} s; underruns: {p['underrun_wait']} waits, "
                f"{p['underrun_unassign']} dropped voices; loader depth mean {p['depth_mean']:.2f}, "
                f"max {p['depth_max']}\n"
            )
        out.append("| metric | n | mean ms | p50 ms | p90 ms | p99 ms | max ms |")
        out.append("|---|---:|---:|---:|---:|---:|---:|")
        for metric in METRICS:
            h = p["hist"].get(metric)
            if h is None:
                continue
            unit = h["unit"]
            # A bucket's upper edge can pass the longest duration measured, which bounds it.
            pct = [
                None if v is None else min(v, h["max"])
                for v in (percentile(h["buckets"], q) for q in (0.5, 0.9, 0.99))
            ]
            cells = [
                metric,
                str(h["n"]),
                fmt_ms(to_ms(h["mean"], unit) if h["n"] else None),
                *(fmt_ms(None if v is None else to_ms(v, unit)) for v in pct),
                fmt_ms(to_ms(h["max"], unit) if h["n"] else None),
            ]
            out.append("| " + " | ".join(cells) + " |")
        out.append("")
        if scans := p.get("scans"):
            out.append("| chunk-table scan | calls | slots visited | slots per call |")
            out.append("|---|---:|---:|---:|")
            for k, v in scans.items():
                per = f"{v['slots'] / v['calls']:.0f}" if v["calls"] else "-"
                out.append(f"| {k} | {v['calls']} | {v['slots']} | {per} |")
            out.append("")
        if card := p.get("card"):
            data = p["hist"].get("read_data")
            rate = ""
            if data and data["n"] and data["mean"] and card["data_sectors"]:
                mb_s = card["data_sectors"] * 512 / (data["mean"] * data["n"])
                rate = f", data at {mb_s:.1f} MB/s"
            out.append(
                f"Card reads during fills: {card['meta_sectors']} single-sector lookups, "
                f"{card['data_calls']} data reads moving {card['data_sectors']} sectors{rate}\n"
            )
        if fs := p.get("fs"):
            parts = [
                f"{t} {v['long_waits']} (max {v['max_us'] / 1000:.2f} ms)"
                for t, v in fs.items()
            ]
            out.append(
                "Filesystem waits of 2 ms or more, by holder: "
                + ", ".join(parts)
                + "\n"
            )
        for tag, fields in p.get("lines", {}).items():
            pairs = " ".join(f"{k}={v}" for k, v in fields.items())
            out.append(f"- {tag}: {pairs}")
        if p.get("lines"):
            out.append("")
        if p["jobs"]:
            out.append("| slowest jobs | max ms | runs |")
            out.append("|---|---:|---:|")
            for job in p["jobs"]:
                out.append(
                    f"| {job['name']} | {job['max_us'] / 1000:.2f} | {job['runs']} |"
                )
            out.append("")
    return "\n".join(out) + "\n"


def problems(run: dict) -> list[str]:
    """Why the capture is incomplete, if it is."""
    found = list(run.get("lost", []))
    if run["done"] is None:
        found.append("no STREAM-BENCH-DONE event")
    for name in PHASES:
        if (
            run["done"] is not None
            and not run["failures"]
            and name not in run["phases"]
        ):
            found.append(f"no {name} phase")
    return found


def git_sha() -> str:
    try:
        r = subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=True,
        )
        return r.stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def today() -> str:
    return datetime.datetime.now(tz=datetime.UTC).astimezone().date().isoformat()


def run_probe(args: argparse.Namespace) -> tuple[int, list[dict]]:
    """Run deluge_jlink.py until the benchmark is done; return its exit code and the events."""
    cmd = [
        sys.executable,
        str(TOOLS / "deluge_jlink.py"),
        args.elf,
        "--until-event",
        "STREAM-BENCH-DONE",
        "--fail-on-event",
        "panic",
        "--json",
        "--quiet",
        "--level",
        "audio_timing=trace",
        "--timeout",
        str(args.timeout),
    ]
    if args.select:
        cmd += ["--select", args.select]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    try:
        events = list(json.loads(proc.stdout).get("events", []))
    except (json.JSONDecodeError, AttributeError):
        print(
            f"stream_bench: exit {proc.returncode} and no JSON result from: {shlex.join(cmd)}: "
            f"{proc.stderr.strip()[-500:]}",
            file=sys.stderr,
        )
        return EXIT_PROBE, []
    if proc.returncode not in (0, 1, 2):
        print(
            f"stream_bench: probe failed ({proc.returncode}): {proc.stderr.strip()}",
            file=sys.stderr,
        )
        return EXIT_PROBE, events
    return proc.returncode, events


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Run the streaming benchmark and tabulate it."
    )
    ap.add_argument("--elf", default="build/RelWithDebInfo/deluge.elf")
    ap.add_argument(
        "--timeout", type=int, default=180, help="seconds before the probe gives up"
    )
    ap.add_argument("--out", default=".superpowers/estate/bench")
    ap.add_argument(
        "--from-capture",
        metavar="FILE",
        help="parse a saved capture (JSONL events) instead of running",
    )
    ap.add_argument(
        "--select",
        default=None,
        metavar="SEL",
        help="passed to deluge_jlink.py, e.g. IP=HOST",
    )
    rig_lock.add_argument(ap)
    args = ap.parse_args(argv)

    if args.from_capture:
        try:
            events = deluge_events.read_events(args.from_capture)
        except (OSError, ValueError) as exc:
            print(f"stream_bench: {exc}", file=sys.stderr)
            return EXIT_INCOMPLETE
    else:
        try:
            with rig_lock.hold(
                rig_lock.host_of(args.select),
                f"stream_bench {Path(args.elf).name}",
                args.wait,
            ):
                code, events = run_probe(args)
        except (rig_lock.RigBusy, rig_lock.RigLockError) as exc:
            print(f"stream_bench: {exc}", file=sys.stderr)
            return rig_lock.EXIT_BUSY
        if code == EXIT_PROBE and not events:
            return code

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    stem = out / f"stream-{today()}-{git_sha()}"
    if not args.from_capture:
        # Kept even from a failed probe run, for what the device said before it failed.
        deluge_events.write_events(stem.with_suffix(".events.jsonl"), events)
        if code == EXIT_PROBE:
            return code

    run = parse_capture(events)
    found = problems(run)
    if found:
        print("stream_bench: incomplete run, no tables written:", file=sys.stderr)
        for p in found:
            print(f"  {p}", file=sys.stderr)
        last = next((e["display"] for e in reversed(events) if e.get("display")), None)
        if last is not None:
            print(f"stream_bench: the device's last line: {last!r}", file=sys.stderr)
        return EXIT_INCOMPLETE

    table = render(run)
    stem.with_suffix(".md").write_text(table)
    meta = {"sha": git_sha(), "date": today(), "elf": args.elf}
    stem.with_suffix(".json").write_text(
        json.dumps({"meta": meta, "run": run}, indent=2) + "\n"
    )
    print(table, end="")
    print(f"stream_bench: wrote {stem}.md and .json", file=sys.stderr)
    if run["failures"] or run["done"]:
        return EXIT_FAILED
    return 0


if __name__ == "__main__":
    sys.exit(main())
