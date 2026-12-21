#!/usr/bin/env python3
"""Boot an image on the J-Trace rig and check it: boot timing, boot errors, memory, and pass/fail.

Usage:
    tools/device_check.py [ELF] [--host HOST] [--window 45] [--out DIR] [--no-park]
                          [--min-sdram-free BYTES] [--min-stack-headroom BYTES] [--expect-harness]

ELF defaults to build/RelWithDebInfo/deluge.elf. The rig (`--host`, `$DELUGE_PROBE_HOST` by default) is
restarted first (tools/rig.py), the image is loaded into RAM through tools/deluge_jlink.py (QSPI is never
written, and no breakpoint is set), and RTT is captured until `--window` seconds after the start (the load
takes about 15). Before the core starts, the program stack is painted with `kStackPaint`
(src/deluge/memory/memory_report.h); the image's "memory report" job sees the paint and logs a `MEM` event
every two seconds: each heap's size, free bytes and their low-water mark, and the stack's high-water mark.
Afterwards the panel is parked dark (tools/rig.py park) and the remote server stopped, unless --no-park.

The capture is the decoder's events (tools/deluge-events, tools/device_events.py names the ones read here). The
report, printed as JSON and written to DIR/device-check.json with the events beside it as
device-check.events.jsonl:
    boot.main_loop_s        stream time of BOOT-MAIN-LOOP, the app entering its main loop
    boot.first_frame_s      stream time of BOOT-FIRST-FRAME, the app's first OLED frame
    boot.sdram_ready        the boot zeroed the SDRAM .bss with the loader's content in place
                            ("SDRAM memory image ready")
    errors                  panics, freezes, error-level events; `warnings` holds warn-level ones
    settings.flash          the flash settings read: FLASH-SETTINGS's fields
    settings.card           each card settings file's CARD-SETTINGS fields (outcome 0 parsed, 1 absent,
                            2 unreadable)
    settings.sd             the SD card's boot state
    memory                  the last MEM event's fields, plus the run's lowest heap free and highest stack use. The SRAM
                            heap is opportunistic (alloc_fast falls back to SDRAM), so it normally fills at
                            boot: its size (`sram`) is the number to watch, not its free bytes
    stack_guard_max_used    the deepest program stack the existing guard saw (stack_guard.cpp's STACK)
    harness                 a rig-harness image's first `@R` and last `@T` (microseconds since boot); with
                            --expect-harness, `harness_ready` and `harness_streaming` (a heartbeat after the
                            first frame) are checks
    checks / passed         each check and the verdict
    parked                  whether the park image reported the panel dark (null with --no-park)

Exit codes: 0 every check passed; 1 a check failed; 3 the probe or the rig failed; 4 usage error.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))
import deluge_events
import rig
import rig_lock

DEFAULT_ELF = REPO / "build" / "RelWithDebInfo" / "deluge.elf"
DEFAULT_OUT = REPO / ".superpowers" / "estate" / "device-check"
# The toolchain is the clone's own, or the one DBT_TOOLCHAIN_PATH names (a worktree has none of its own).
NM = (
    Path(os.environ.get("DBT_TOOLCHAIN_PATH") or REPO)
    / "toolchain"
    / "current"
    / "atfe"
    / "bin"
    / "llvm-nm"
)
# src/deluge/memory/memory_report.h's kStackPaint.
STACK_PAINT = 0x57ACC0DE

# Text the device writes outside a site or a Rust log record when it stops: a stack collision, a fault.
FATAL = re.compile(
    r"panicked at|COLLISION|HardFault|data abort|prefetch abort|undefined instr",
    re.IGNORECASE,
)
SD_STATES = ("sd: boot_init", "sd: init failed", "sd: card ready")


def symbols(elf: Path) -> dict[str, int]:
    out = subprocess.run(
        [str(NM), str(elf)], capture_output=True, text=True, check=True
    ).stdout
    found = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            found[parts[2]] = int(parts[0], 16)
    return found


def analyse(events: list[dict]) -> dict:
    report: dict = {
        "boot": {"main_loop_s": None, "first_frame_s": None, "sdram_ready": False},
        "errors": [],
        "warnings": [],
        "settings": {"flash": None, "card": [], "sd": []},
        "memory": None,
        "stack_guard_max_used": None,
        "harness": {"ready_us": None, "last_heartbeat_us": None},
    }
    boot = report["boot"]
    mems = []
    for event in events:
        kind, text = event.get("kind"), event.get("text", "")
        shown = event.get("display") or text
        # A rig-harness line (tools/rig_session.py): panel state, never a log line.
        if kind == "text" and text.startswith("@"):
            words = text.split()
            harness = report["harness"]
            if words[0] == "@R" and harness["ready_us"] is None and len(words) > 2:
                harness["ready_us"] = int(words[2])
            elif words[0] == "@T" and len(words) > 2:
                harness["last_heartbeat_us"] = int(words[2])
            continue
        name = deluge_events.event_name(event)
        level = event.get("level")
        if (
            name in ("panic", "CONTRACT")
            or level == "error"
            or (kind == "text" and FATAL.search(text))
        ):
            report["errors"].append(shown)
        elif level == "warn":
            report["warnings"].append(shown)
        fields = event.get("fields", {}) if kind == "log" else {}
        if name == "BOOT-MAIN-LOOP" and boot["main_loop_s"] is None:
            boot["main_loop_s"] = event["t"]
        elif name == "BOOT-FIRST-FRAME" and boot["first_frame_s"] is None:
            boot["first_frame_s"] = event["t"]
        elif name == "FLASH-SETTINGS":
            report["settings"]["flash"] = fields
        elif name == "CARD-SETTINGS":
            report["settings"]["card"].append(fields)
        elif name == "MEM":
            mems.append(fields)
        elif name == "STACK":
            report["stack_guard_max_used"] = max(
                report["stack_guard_max_used"] or 0, fields["used"]
            )
        elif kind == "rust-log":
            if "SDRAM memory image ready" in text:
                boot["sdram_ready"] = True
            if any(state in text for state in SD_STATES):
                report["settings"]["sd"].append(text)
    if mems:
        last = dict(mems[-1])
        last["reports"] = len(mems)
        last["sram_min_seen"] = min(m.get("sram_min", 0) for m in mems)
        last["sdram_min_seen"] = min(m.get("sdram_min", 0) for m in mems)
        last["stack_hw_max"] = max(m.get("stack_hw", 0) for m in mems)
        report["memory"] = last
    return report


def verdict(
    report: dict,
    min_sdram_free: int,
    min_stack_headroom: int,
    expect_harness: bool = False,
) -> dict:
    boot, mem = report["boot"], report["memory"]
    checks = {
        "reached_main_loop": boot["main_loop_s"] is not None,
        "drew_first_frame": boot["first_frame_s"] is not None,
        "sdram_ready": boot["sdram_ready"],
        "no_errors": not report["errors"],
        "memory_reported": mem is not None,
    }
    if expect_harness:
        harness = report["harness"]
        checks["harness_ready"] = harness["ready_us"] is not None
        # The stream still runs once the app draws: a heartbeat after the first frame.
        checks["harness_streaming"] = (
            boot["first_frame_s"] is not None
            and harness["last_heartbeat_us"] is not None
            and harness["last_heartbeat_us"] >= boot["first_frame_s"] * 1e6
        )
    if mem is not None:
        checks["sdram_free_floor"] = mem["sdram_min_seen"] >= min_sdram_free
        checks["stack_headroom"] = (
            mem["stack"] - mem["stack_hw_max"] >= min_stack_headroom
        )
    return checks


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Boot an image on the rig and check it.")
    ap.add_argument("elf", nargs="?", type=Path, default=DEFAULT_ELF)
    ap.add_argument(
        "--host",
        default=os.environ.get("DELUGE_PROBE_HOST"),
        help="the probe's ssh host (default $DELUGE_PROBE_HOST)",
    )
    ap.add_argument(
        "--window",
        type=float,
        default=45.0,
        help="seconds for the load and the RTT capture together",
    )
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT)
    ap.add_argument(
        "--no-park",
        action="store_true",
        help="leave the image running and the server up",
    )
    ap.add_argument(
        "--expect-harness",
        action="store_true",
        help="the image is a rig-harness build: require its ready line and its stream after the first frame",
    )
    ap.add_argument("--park-elf", type=Path, default=rig.DEFAULT_PARK)
    ap.add_argument(
        "--min-sdram-free",
        type=int,
        default=4 << 20,
        help="lowest SDRAM heap free bytes to pass",
    )
    ap.add_argument(
        "--min-stack-headroom",
        type=int,
        default=4 * 1024,
        help="least unused program stack to pass",
    )
    rig_lock.add_argument(ap)
    args = ap.parse_args(argv)
    if not args.host:
        print(
            "device_check: no --host and $DELUGE_PROBE_HOST is unset", file=sys.stderr
        )
        return 4
    if not args.elf.exists():
        print(f"device_check: no such ELF: {args.elf}", file=sys.stderr)
        return 4

    syms = symbols(args.elf)
    lo, hi = syms.get("program_stack_start"), syms.get("program_stack_end")
    if lo is None or hi is None or hi <= lo:
        print("device_check: the ELF names no program stack to paint", file=sys.stderr)
        return 4

    return rig_lock.guarded(
        args.host,
        f"device_check {args.elf.name}",
        args.wait,
        lambda: check(args, lo, hi),
    )


def paint_arg(lo: int, hi: int) -> str:
    """deluge_jlink's `--paint` for the stack from `lo` to `hi`, in whole words: a paint is a run of its word."""
    return f"{lo:#x}:{(hi - lo) & ~3:#x}:{STACK_PAINT:#x}"


def check(args: argparse.Namespace, lo: int, hi: int) -> int:
    args.out.mkdir(parents=True, exist_ok=True)
    # The Pi's server occasionally refuses one restart; a second normally takes.
    if not any(rig.restart(args.host) for _ in range(3)):
        print(
            f"device_check: could not restart the rig on {args.host}", file=sys.stderr
        )
        return 3

    cmd = [
        sys.executable, str(REPO / "tools" / "deluge_jlink.py"), str(args.elf),
        "--select", f"IP={rig.probe_address(args.host)}",
        "--timeout", str(args.window), "--json", "--quiet",
        "--fail-on-event", "panic", "--fail-on-event", "CONTRACT",
        "--paint", paint_arg(lo, hi),
    ]  # fmt: skip
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    try:
        run = json.loads(proc.stdout)
    except json.JSONDecodeError:
        run = {"exit": "probe-error", "error": proc.stderr.strip()[-500:], "events": []}
    events = run.get("events", [])
    deluge_events.write_events(args.out / "device-check.events.jsonl", events)

    report = {
        "elf": str(args.elf),
        "probe_exit": run.get("exit"),
        "probe_error": run.get("error"),
    }
    report.update(analyse(events))
    report["checks"] = verdict(
        report, args.min_sdram_free, args.min_stack_headroom, args.expect_harness
    )
    report["passed"] = run.get("exit") in ("completed", "pattern") and all(
        report["checks"].values()
    )
    report["warnings_count"] = len(report["warnings"])

    report["parked"] = None
    if not args.no_park:
        report["parked"] = rig.park(args.host, args.park_elf)
        rig.stop(args.host)

    (args.out / "device-check.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))
    if run.get("exit") not in ("completed", "pattern", "fail"):
        return 3
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
