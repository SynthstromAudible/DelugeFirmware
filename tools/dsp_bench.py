#!/usr/bin/env python3
"""Flash the DSP bench build, capture its BENCH events over RTT and tabulate them.

Usage:
    tools/dsp_bench.py [--elf build/RelWithDebInfo/deluge.elf] [--timeout 120]
                       [--out .superpowers/estate/bench] [--from-capture FILE] [--select SEL]

The ELF is built with `./dbt configure -DDELUGE_DSP_BENCH=ON`. By default the script runs
deluge_jlink.py, which decodes the device's event stream, until the device's BENCH-PARKED event,
failing on a panic or a BENCH-ERROR event, and reads the events from its --json result; it saves them
beside the table as <stem>.events.jsonl. --from-capture parses a saved capture (JSONL, one event per
line) instead, for re-tabulating.

A bench image never starts the app. After BENCH-DONE it turns off the pads, button LEDs, gold-knob
indicators and OLED, which keep their state across a CPU reset, then logs BENCH-PARKED and parks. The
script waits for that event before the probe detaches, so the device it leaves running is dark. A
complete run without it is still written, with a warning that the device may still be lit and the
last line it printed; "parked" in the JSON meta records which.

The device's events (tools/device_events.py lists their fields):
    BENCH case n [lanes] k cycles l1d_refill inst dc_stall issue_empty neon
        one measurement. A case of N lanes (`lanes` present, N > 1) renders blocks of n frames, N
        samples each; its cps is per channel-sample, cycles / (k*n*N), and the table divides its
        events by N too and shows its n as `<n>x<N>`.
    BENCH-DONE cases
        the run's end: cases counts the BENCH events before it, the per-size `calibration` ones
        included.
    BENCH-INFO key value
        metadata (today dbgauthstatus, the Cortex-A9 DBGAUTHSTATUS register, and the runtime
        self-check's values): not measurements, not counted by BENCH-DONE, recorded under "info" in
        the JSON meta as 0x and eight hex digits.
    BENCH-ERROR
        a case that could not run.
Other events are ignored. The run is complete only when BENCH-DONE is present, its count equals the
BENCH events read and no event is malformed or a BENCH-ERROR.

cps is computed here, as cycles per channel-sample to two decimals, rounded half up (`per_sample`).

A complete run is then checked for sanity:
  * `calibration_loop` is present at every block size n in the run, with `inst` in
    [1024*n, 1024*n + 2048] and `cps` at least 32.00 (the arithmetic is in cases.h);
  * BENCH-INFO dbgauthstatus is present with SNE, bit 6, set: without it the event counters do not
    count in Secure state.
A failure means the counters, not the components, are at fault.

Output, in --out: <YYYY-MM-DD>-<git short sha>.md (a Markdown table: case, n, cps, cycles and each
event per sample, to two decimals) and .json (the records plus the run's metadata, its "sanity"
result among it: {"passed": bool, "failures": [...]}). A run that fails the sanity check is still
written, with a `**SANITY CHECK FAILED**` banner line above the table. Re-running on the same sha
overwrites. Nothing but the events is written for an incomplete run.

Exit codes:
    0  success
    2  incomplete or malformed capture (only the events written)
    3  the probe script failed (its own exit code is in the message)
    4  the run is complete but fails the sanity check (the marked table is written)
"""

import argparse
import datetime
import json
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
import deluge_events
import device_events
import rig_lock

REPO = TOOLS.parent
PROBE_SCRIPT = "deluge_jlink.py"
EVENTS = ("l1d_refill", "inst", "dc_stall", "issue_empty", "neon")
INT_FIELDS = ("n", "k", "cycles", *EVENTS)
PARKED = "BENCH-PARKED"
CALIBRATION_LOOP = "calibration_loop"
# calibration_loop renames 4 instructions * 4 iterations per sample in each block, plus under 32
# instructions of per-block constant: inst lies in [16*k*n, 16*k*n + 32*k], [1024*n, 1024*n + 2048] at
# the device's k = 64.
LOOP_INST_PER_BLOCK_SAMPLE = 16
LOOP_INST_SLACK_PER_BLOCK = 32
LOOP_MIN_CPS_HUNDREDTHS = 3200
DBGAUTHSTATUS_SNE = 1 << 6
EXIT_INCOMPLETE = 2
EXIT_PROBE = 3
EXIT_INSANE = 4


class Record(NamedTuple):
    """One BENCH event. `cps` is its cycles per channel-sample, as two-decimal text."""

    case: str
    n: int
    k: int
    cycles: int
    cps: str
    l1d_refill: int
    inst: int
    dc_stall: int
    issue_empty: int
    neon: int
    lanes: int = 1


class Capture(NamedTuple):
    """What a stream of events contained."""

    records: list[Record]
    done_count: int | None
    errors: list[str]
    info: dict[str, str]
    parked: bool
    lost: list[str]


def record(event: dict) -> Record:
    """The Record of a BENCH event; raise ValueError naming what is wrong."""
    fields = device_events.fields(event, "BENCH")
    missing = [f for f in ("case", *INT_FIELDS) if f not in fields]
    if missing:
        raise ValueError("missing field " + ", ".join(missing))
    numbers = {f: fields[f] for f in INT_FIELDS}
    lanes = fields.get("lanes", 1)
    bad = [f for f, v in [*numbers.items(), ("lanes", lanes)] if not isinstance(v, int)]
    if bad:
        raise ValueError("non-integer field " + ", ".join(bad))
    if lanes < 1:
        raise ValueError(f"lanes {lanes} is below 1")
    cps = per_sample(numbers["cycles"], numbers["k"], numbers["n"], lanes)
    return Record(case=str(fields["case"]), cps=cps, lanes=lanes, **numbers)


def parse_capture(events: list[dict]) -> Capture:
    """Pick the BENCH events out of a capture, and whether the device parked after them.

    Events after BENCH-DONE are not measurements; only BENCH-PARKED is looked for there.
    """
    records: list[Record] = []
    errors: list[str] = []
    info: dict[str, str] = {}
    done_count = None
    parked = False
    for number, event in enumerate(events, start=1):
        name = deluge_events.event_name(event)
        if done_count is not None:
            if name == PARKED:
                parked = True
                break
            continue
        if name == "BENCH-ERROR":
            errors.append(f"event {number}: {event.get('text', '')}")
        elif name in ("BENCH", "BENCH-INFO", "BENCH-DONE"):
            try:
                if name == "BENCH":
                    records.append(record(event))
                elif name == "BENCH-INFO":
                    fields = device_events.fields(event, name)
                    info[str(fields["key"])] = f"0x{int(fields['value']):08x}"
                else:
                    done_count = int(device_events.fields(event, name)["cases"])
            except (KeyError, TypeError, ValueError) as e:
                errors.append(f"event {number}: malformed {name}: {e}")
    return Capture(
        records, done_count, errors, info, parked, deluge_events.lost(events)
    )


def last_line(events: list[dict]) -> str | None:
    """The capture's last event's text line, or None when none has one.

    For a run that did not park it says where the device stopped: a boot step after BENCH-DONE
    means its boot stalled before the park task ran, while BENCH-DONE itself means nothing
    reached the probe after it.
    """
    return next((e["display"] for e in reversed(events) if e.get("display")), None)


def per_sample(count: int, k: int, n: int, lanes: int = 1) -> str:
    """count / (k*n*lanes) to two decimals, rounded half up, in integers; 0.00 for no samples."""
    samples = k * n * lanes
    if samples == 0:
        return "0.00"
    hundredths = (100 * count + samples // 2) // samples
    return f"{hundredths // 100}.{hundredths % 100:02d}"


def render_table(records: list[Record]) -> str:
    """The Markdown table: events are per channel-sample, and a case of several lanes shows n as <n>x<lanes>."""
    head = ["case", "n", "cps", "cycles", *(f"{e}/sample" for e in EVENTS)]
    out = [
        "| " + " | ".join(head) + " |",
        "| --- | ---: | ---: | ---: | " + " | ".join(["---:"] * len(EVENTS)) + " |",
    ]
    for r in records:
        n = str(r.n) if r.lanes == 1 else f"{r.n}x{r.lanes}"
        cells = [r.case, n, r.cps, str(r.cycles)]
        cells += [per_sample(getattr(r, e), r.k, r.n, r.lanes) for e in EVENTS]
        out.append("| " + " | ".join(cells) + " |")
    return "\n".join(out) + "\n"


def problems(cap: Capture) -> list[str]:
    """Why the capture is not a complete run; empty when it is."""
    found = list(cap.errors) + cap.lost
    if cap.done_count is None:
        found.append("no BENCH-DONE event: the run did not finish")
    elif cap.done_count != len(cap.records):
        found.append(
            f"BENCH-DONE counts {cap.done_count} results but {len(cap.records)} BENCH events were read"
        )
    return found


def cps_hundredths(cps: str) -> int:
    """A two-decimal cps text as hundredths."""
    whole, _, fraction = cps.partition(".")
    return int(whole) * 100 + int(fraction)


def sanity(cap: Capture) -> list[str]:
    """Why a complete capture's counters are not to be trusted; empty when they are."""
    found = []
    for n in sorted({r.n for r in cap.records}):
        loops = [r for r in cap.records if r.case == CALIBRATION_LOOP and r.n == n]
        if not loops:
            found.append(f"no {CALIBRATION_LOOP} result at n={n}")
        for r in loops:
            low = LOOP_INST_PER_BLOCK_SAMPLE * r.k * n
            high = low + LOOP_INST_SLACK_PER_BLOCK * r.k
            if not low <= r.inst <= high:
                found.append(
                    f"{CALIBRATION_LOOP} n={n}: inst={r.inst} is outside [{low}, {high}]"
                )
            if cps_hundredths(r.cps) < LOOP_MIN_CPS_HUNDREDTHS:
                found.append(f"{CALIBRATION_LOOP} n={n}: cps={r.cps} is below 32.00")
    status = cap.info.get("dbgauthstatus")
    if status is None:
        found.append("no BENCH-INFO dbgauthstatus event")
    else:
        try:
            value = int(status, 16)
        except ValueError:
            found.append(f"dbgauthstatus={status} is not a hex number")
        else:
            if not value & DBGAUTHSTATUS_SNE:
                found.append(
                    f"dbgauthstatus={status}: SNE (bit 6) is clear, so the event"
                    " counters do not count in Secure state"
                )
    return found


def git_sha() -> str:
    """The repository's short HEAD sha."""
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
    """Today's date, ISO."""
    return datetime.datetime.now(tz=datetime.UTC).astimezone().date().isoformat()


def elf_stamp(elf: str) -> str | None:
    """The ELF's mtime, ISO, as its identity; None when it is not on disk."""
    try:
        mtime = Path(elf).stat().st_mtime
    except OSError:
        return None
    return datetime.datetime.fromtimestamp(mtime, tz=datetime.UTC).isoformat(
        timespec="seconds"
    )


def run_probe(args: argparse.Namespace) -> tuple[int, list[dict]]:
    """Run the probe script; return its exit code and the events it captured."""
    cmd = [
        sys.executable,
        str(TOOLS / PROBE_SCRIPT),
        args.elf,
        "--until-event",
        PARKED,
        "--fail-on-event",
        "panic",
        "--fail-on-event",
        "BENCH-ERROR",
        "--json",
        "--quiet",
        "--timeout",
        str(args.timeout),
    ]
    if args.select:
        cmd += ["--select", args.select]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    try:
        events = list(json.loads(proc.stdout).get("events", []))
    except (json.JSONDecodeError, AttributeError):
        events = []
        if proc.returncode in (0, 1, 2):
            print(
                f"dsp_bench: the probe script exited {proc.returncode} with no JSON result: "
                f"{proc.stderr.strip()[-500:]}",
                file=sys.stderr,
            )
            return EXIT_PROBE, events
    if proc.returncode not in (0, 1, 2):
        print(
            f"dsp_bench: probe failed ({proc.returncode}): {proc.stderr.strip()}",
            file=sys.stderr,
        )
        return EXIT_PROBE, events
    return proc.returncode, events


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Flash the DSP bench build, capture BENCH events and tabulate them."
    )
    ap.add_argument("--elf", default="build/RelWithDebInfo/deluge.elf")
    ap.add_argument(
        "--timeout", type=int, default=120, help="seconds before the probe gives up"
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
        help="passed to the probe script's --select, e.g. IP=HOST for a remote J-Link",
    )
    rig_lock.add_argument(ap)
    args = ap.parse_args(argv)

    out = Path(args.out)
    if args.from_capture:
        try:
            events = deluge_events.read_events(args.from_capture)
        except (OSError, ValueError) as exc:
            print(f"dsp_bench: {exc}", file=sys.stderr)
            return EXIT_INCOMPLETE
        probe = "capture"
    else:
        try:
            with rig_lock.hold(
                rig_lock.host_of(args.select),
                f"dsp_bench {Path(args.elf).name}",
                args.wait,
            ):
                code, events = run_probe(args)
        except (rig_lock.RigBusy, rig_lock.RigLockError) as exc:
            print(f"dsp_bench: {exc}", file=sys.stderr)
            return rig_lock.EXIT_BUSY
        probe = "jlink"
        # Kept even from a failed probe run, for what the device said before it failed.
        if events or code in (0, 1, 2):
            out.mkdir(parents=True, exist_ok=True)
            saved = out / f"{today()}-{git_sha()}.events.jsonl"
            deluge_events.write_events(saved, events)
            print(f"dsp_bench: the events are in {saved}", file=sys.stderr)
        if code not in (0, 1, 2):
            return code

    cap = parse_capture(events)
    found = problems(cap)
    if found:
        print("dsp_bench: incomplete run, no table written:", file=sys.stderr)
        for p in found:
            print(f"  {p}", file=sys.stderr)
        return EXIT_INCOMPLETE

    failures = sanity(cap)
    meta = {
        "sha": git_sha(),
        "date": today(),
        "probe": probe,
        "elf": args.elf,
        "elf_mtime": elf_stamp(args.elf),
        "info": cap.info,
        "parked": cap.parked,
        "sanity": {"passed": not failures, "failures": failures},
    }
    out.mkdir(parents=True, exist_ok=True)
    stem = out / f"{meta['date']}-{meta['sha']}"
    table = render_table(cap.records)
    if failures:
        table = f"**SANITY CHECK FAILED**: {'; '.join(failures)}\n\n{table}"
    stem.with_suffix(".md").write_text(table)
    doc = {"meta": meta, "records": [r._asdict() for r in cap.records]}
    stem.with_suffix(".json").write_text(json.dumps(doc, indent=2) + "\n")
    print(table, end="")
    print(f"dsp_bench: wrote {stem}.md and .json", file=sys.stderr)
    if not cap.parked:
        print(
            "dsp_bench: warning: no BENCH-PARKED event after BENCH-DONE; "
            "the pads, LEDs and OLED may still be lit",
            file=sys.stderr,
        )
        print(
            f"dsp_bench: the device's last line: {last_line(events)!r}", file=sys.stderr
        )
    if failures:
        print("dsp_bench: the run fails the sanity check:", file=sys.stderr)
        for f in failures:
            print(f"  {f}", file=sys.stderr)
        return EXIT_INSANE
    return 0


if __name__ == "__main__":
    sys.exit(main())
