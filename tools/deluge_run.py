#!/usr/bin/env python3
"""deluge_run.py -- load an image into the Deluge with probe-rs and launch it.

RTT capture is deluge_jlink.py's: the event stream is binary, and its decoder reads J-Link's RTT port. This tool
loads and launches, for callers (CI, scripts, agents) that need the image running and nothing read back.

The load goes through the app-loader's menu (tools/probe_load.py): the probe asks the next boot to hold, resets the
board, waits for the loader, writes the ELF's segments and requests the launch; the loader's answer says whether it
launched.

Target is the RZ/A1LU (R7S721020), a Cortex-A9 -- see probe-rs' RZA1L.yaml.

Examples:
    tools/deluge_run.py build/Debug/deluge.elf
    tools/deluge_run.py firmware.elf --json

Exit codes:
    0  the loader launched the image
    3  probe/load error (the load was refused or failed)
    4  usage error (bad arguments, missing file, an ELF the loader cannot take)
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import probe_load
from deluge_trace.elf import Elf

DEFAULT_CHIP = "R7S721020"
DEFAULT_SPEED = 4000

# The installed probe-rs may have been built before RZA1L.yaml was corrected
# (an older build capped InternalSRAM at 0x2009FFFF, which rejects any image
# reaching above it). Prefer the checked-out target file when we can find it.
DEFAULT_CHIP_DESC_CANDIDATES = [
    os.path.expanduser("~/GitHub/probe-rs/probe-rs/targets/RZA1L.yaml"),
]


@dataclass
class Result:
    backend: str = "probe-rs"
    elf: str = ""
    chip: str = ""
    flashed: bool = False
    exit: str = ""  # launched | probe-error | usage
    elapsed: float = 0.0
    # Always empty: RTT is read by deluge_jlink.py. Kept so the JSON keeps its shape.
    rtt: list[str] = field(default_factory=list)
    error: str | None = None


def base_args(args: argparse.Namespace) -> list[str]:
    """The program and the options every probe-rs sub-command takes: `[probe-rs, "--chip", chip, ...]`."""
    probe_rs = shutil.which(args.probe_rs) or args.probe_rs
    cmd = [probe_rs, "--chip", args.chip]
    if args.protocol:
        cmd += ["--protocol", args.protocol]
    if args.speed:
        cmd += ["--speed", str(args.speed)]
    if args.probe:
        cmd += ["--probe", args.probe]
    if args.chip_description_path:
        cmd += ["--chip-description-path", args.chip_description_path]
    return cmd


_HEX_WORD = re.compile(r"(?<![\w:])(?:0x)?([0-9a-fA-F]{1,8})(?![\w:])")


def words(read_stdout: str) -> list[int]:
    """The values `probe-rs read` printed, with or without a 0x prefix; an `addr:` label is not a value."""
    return [int(m[1], 16) for m in _HEX_WORD.finditer(read_stdout)]


def held(read_stdout: str) -> bool:
    return probe_load.HELD in words(read_stdout)


def _run(cmd: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, capture_output=True, text=True, check=False)


def _read_words(run: Callable, cmd: list[str]) -> list[int] | None:
    """The words a probe-rs read printed; None when it failed or printed none."""
    out = run(cmd)
    got = words(out.stdout) if out.returncode == 0 else []
    return got or None


def _read_word(run: Callable, base: list[str], addr: int) -> int | None:
    got = _read_words(run, probe_load.read_probe_rs(base, addr))
    return got[0] if got else None


def _failed(cmd: list[str]) -> str:
    return f"{' '.join(cmd[:2])} failed"


def _read_failed(what: str, addr: int) -> str:
    return f"{what} read failed: probe-rs read of {addr:#x} printed no word"


def preflight_load(run: Callable, base: list[str]) -> str | None:
    """Check the trace pins before the hold-and-reset; the refusal's reason, or None when the loader can boot.

    A set TRCMUX_SEL is cleared once and the reads repeated. A read that fails refuses: it is never taken for 0."""

    def read(addr: int) -> int:
        word = _read_word(run, base, addr)
        if word is None:
            raise probe_load.ReadError(_read_failed("preflight", addr))
        return word

    def look(cleared: bool) -> tuple[probe_load.Preflight, int]:
        jttrcsel = read(probe_load.ICEREG_JTTRCSEL)
        vector0 = read(probe_load.XIP_BASE)
        return probe_load.preflight(jttrcsel, vector0, cleared=cleared), jttrcsel

    try:
        verdict, jttrcsel = look(False)
        if verdict.action is probe_load.Action.CLEAR:
            for cmd in probe_load.clear_trcmux_probe_rs(base, jttrcsel):
                if run(cmd).returncode != 0:
                    return _failed(cmd)
            verdict, _ = look(True)
    except probe_load.ReadError as exc:
        return str(exc)
    return verdict.message if verdict.action is probe_load.Action.REFUSE else None


def diagnose_never_held(run: Callable, base: list[str]) -> str:
    """Say why the loader never held. probe-rs reads memory only, so the core's state is not read; a memory read
    that fails is said as not read too."""
    jttrcsel, vectors, mailbox = (
        _read_words(run, cmd) for cmd in probe_load.diagnose_reads_probe_rs(base)
    )
    return probe_load.diagnose_hold_timeout(
        None,
        None,
        jttrcsel[0] if jttrcsel else None,
        vectors,
        mailbox[0] if mailbox else None,
    )


def launch_answer(run: Callable, base: list[str]) -> str | None:
    """Watch the state word after the launch request: the refusal's reason, NOT_TAKEN_MESSAGE, or None for a launch.

    The loader sees the request only while the core runs, so this is the step that needs it running after
    probe-rs's writes. Whether a probe-rs `write` or `read` leaves the core halted is checked on the rig; if one
    does, the word stays PLCH for the whole window and this says so instead of attaching to a core that never
    launched."""
    box = probe_load.MAILBOX + probe_load.MIRROR
    poll = probe_load.poll_mailbox_probe_rs(base)
    states: list[int] = []
    # Bounded by time, not reads: each probe-rs read is a process of its own. Two reads at least, so a slow first
    # one is never the only answer.
    deadline = time.monotonic() + probe_load.LAUNCH_WAIT_S
    while len(states) < 2 or time.monotonic() < deadline:
        time.sleep(probe_load.LAUNCH_POLL_S)
        got = _read_words(run, poll)
        if got is None:
            return _read_failed("the launch answer", box)
        states.append(got[0])
        if got[0] == probe_load.HELD:
            break
    outcome = probe_load.launch_outcome(states)
    if outcome is probe_load.LaunchOutcome.REFUSED:
        code = _read_words(run, probe_load.read_refusal_probe_rs(base))
        if code is None:
            return _read_failed("the refusal code", box + probe_load.REFUSAL_CODE)
        return probe_load.refusal_reason(code[0])
    if outcome is probe_load.LaunchOutcome.NOT_TAKEN:
        return probe_load.NOT_TAKEN_MESSAGE
    return None


def load_through_loader(
    args: argparse.Namespace, files: Path, run: Callable = _run
) -> str | None:
    """Preflight, hold the loader, write the image, request the launch and watch for the loader's answer; an error
    string, or None once the loader is launching.

    A PlanError (an ELF the loader cannot take) propagates."""
    base = base_args(args)
    p = probe_load.plan(Elf(args.elf))
    refusal = preflight_load(run, base)
    if refusal:
        return refusal
    before, after = probe_load.probe_rs_steps(p, files, base)
    for cmd in before:
        if run(cmd).returncode != 0:
            return _failed(cmd)
    time.sleep(probe_load.HOLD_WAIT_S)
    poll = probe_load.poll_mailbox_probe_rs(base)
    for _ in range(probe_load.HOLD_POLLS):
        if held(run(poll).stdout):
            break
        time.sleep(probe_load.HOLD_POLL_S)
    else:
        return diagnose_never_held(run, base)
    for cmd in after:
        if run(cmd).returncode != 0:
            return _failed(cmd)
    return launch_answer(run, base)


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        prog="deluge_run.py",
        description="Load an image into the Deluge with probe-rs and launch it.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__.split("Examples:")[1],
    )
    ap.add_argument("elf", help="path to the ELF to load and launch")
    ap.add_argument(
        "--chip", default=DEFAULT_CHIP, help=f"probe-rs chip (default {DEFAULT_CHIP})"
    )
    ap.add_argument(
        "--protocol", default=None, choices=["swd", "jtag"], help="wire protocol"
    )
    ap.add_argument(
        "--speed", type=int, default=DEFAULT_SPEED, help="probe speed in kHz"
    )
    ap.add_argument("--probe", default=None, help="probe selector, VID:PID[:Serial]")
    ap.add_argument("--probe-rs", default="probe-rs", help="probe-rs binary to invoke")
    ap.add_argument(
        "--chip-description-path",
        default=None,
        metavar="YAML",
        help="target description override; defaults to the checked-out RZA1L.yaml if present",
    )
    ap.add_argument(
        "--json", action="store_true", help="emit the result as JSON on stdout"
    )
    ap.add_argument("--quiet", action="store_true", help="print nothing but an error")
    return ap


def main() -> int:
    args = build_parser().parse_args()

    if not os.path.isfile(args.elf):
        print(f"deluge_run: no such ELF: {args.elf}", file=sys.stderr)
        return 4
    if shutil.which(args.probe_rs) is None and not os.path.isfile(args.probe_rs):
        print(f"deluge_run: probe-rs not found: {args.probe_rs}", file=sys.stderr)
        return 4

    if args.chip_description_path is None:
        for cand in DEFAULT_CHIP_DESC_CANDIDATES:
            if os.path.isfile(cand):
                args.chip_description_path = cand
                break

    res = Result(elf=os.path.abspath(args.elf), chip=args.chip)
    started = time.monotonic()
    files = Path(tempfile.mkdtemp(prefix="deluge-probe-load-"))
    try:
        error = load_through_loader(args, files)
    except (probe_load.PlanError, ValueError) as exc:
        res.exit, res.error = "usage", f"cannot load through the loader: {exc}"
        emit(res, args)
        return 4
    finally:
        shutil.rmtree(files, ignore_errors=True)
    res.elapsed = round(time.monotonic() - started, 3)
    if error:
        res.exit, res.error = "probe-error", error
        emit(res, args)
        return 3
    res.flashed = True
    res.exit = "launched"
    emit(res, args)
    return 0


def emit(res: Result, args: argparse.Namespace) -> None:
    """The result: JSON on stdout, else a summary on stderr. --quiet keeps only an error, which is never dropped."""
    if args.json:
        print(json.dumps(res.__dict__, indent=2))
    elif args.quiet:
        if res.error:
            print(f"deluge_run: {res.exit} -- {res.error}", file=sys.stderr)
    else:
        summary = f"deluge_run: {res.exit} in {res.elapsed:g}s"
        if res.error:
            summary += f" -- {res.error}"
        print(summary, file=sys.stderr)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
