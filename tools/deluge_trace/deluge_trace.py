#!/usr/bin/env python3
"""PTM instruction trace of one function on the Deluge, end to end.

    tools/deluge_trace/deluge_trace.py run --elf build/RelWithDebInfo/deluge.elf \\
        --function 'deluge::bench::MonoVecGainCase::block' [--host HOST | --local]

  1. resolve each --function to its address range from the ELF's symbols (here, where the toolchain is);
  2. capture (capture.py) and decode (decode.py) where the J-Trace is plugged in: on --host over ssh,
     copying the tool, the JLinkScript and a debug-stripped copy of the ELF to a scratch directory
     there; or here with --local. The trace needs the probe's own USB, so a remote probe through
     JLinkRemoteServer cannot capture it;
  3. bring the results back to .superpowers/estate/trace/<date>-<sha>-<function>/ and write the report
     (report.py) there: report.md, report.json, plus meta.json, rtt.txt, trace.bin, decode.txt and
     jlink.log from the capture.

The image must be one that ends by itself: by default the run stops at a bench image's
`bench: parked` line, after which the device is dark (configure with -DDELUGE_DSP_BENCH=ON). The
image goes through the app-loader's menu into RAM; flash is never written. The trace pins (TRCMUX_SEL)
are selected only once the app is running, and are released when the capture ends. They hold the SPI flash's
pins while selected; a watchdog reset does not release them, only clearing them or a power cycle does.

    tools/deluge_trace/deluge_trace.py report <run directory> --elf <elf>

re-runs the report over a run's decode.

Exit codes are capture.py's (0 captured, 1 a --fail-on line matched, 2 timed out, 3 probe or target
error, 4 usage), or 5 when the decode failed.

Gate ptm-trace-tool:
    the PTM trace tool's host side: function names resolve to one address range (bare or full signature, Thumb bit
    cleared, overloads refused), the CoreSight ROM walk finds the trace path and programming writes the PTM, funnel, ETF
    and TPIU as the rig needs them, the OpenCSD snapshot names a Cortex-A9 and a PFT 1.0 PTM with the registers used,
    the J-Trace's reversed RAWTRACE bytes are put back in port order without frame syncs, and the report times blocks,
    loop iterations and instructions from a canned decode; the profile's shadow call stack charges self and inclusive
    cycles through calls, returns, tail calls and recursion, keeps an interrupt's cycles and code found after a gap
    behind a barrier, re-anchors frames across a loss of sync, and says when gaps leave its call stacks unreliable
"""

from __future__ import annotations

import argparse
import datetime
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.append(str(HERE.parent))

import elf
import report
import rig
import rig_lock
import symbols
import trace_profile

PROBE_SIDE = ("capture.py", "decode.py", "jlink.py", "coresight.py", "elf.py")
# The probe side also needs tools/probe_load.py, which capture.py imports.
PROBE_SIDE_SHARED = ("probe_load.py",)
# DELUGE_JLINKSCRIPT when set (e.g. the pinned SDK's cargo checkout), else the one in a deluge-sdk clone beside this
# checkout.
DEFAULT_SCRIPT = Path(
    os.environ.get("DELUGE_JLINKSCRIPT")
    or REPO.parent / "deluge-sdk/rza1_debug.JLinkScript"
)
DEFAULT_OUT = REPO / ".superpowers/estate/trace"
OBJCOPY_CANDIDATES = (
    "llvm-objcopy",
    str(
        Path(os.environ.get("DBT_TOOLCHAIN_PATH") or REPO)
        / "toolchain/current/arm-none-eabi-gcc/bin/arm-none-eabi-objcopy"
    ),
)
# What comes back from the probe's side: everything but the snapshot's copies of the image's code.
PULL_EXCLUDE = "mem_*.bin"
EXIT_DECODE = 5


def probe_side_files() -> list[Path]:
    """The files copied to the probe's host: capture.py, what it imports, and the shared probe_load.py."""
    return [HERE / f for f in PROBE_SIDE] + [HERE.parent / f for f in PROBE_SIDE_SHARED]


def git_sha() -> str:
    try:
        return subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=True,
        ).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def slug(name: str) -> str:
    """A directory-safe tag for a function: its last two name components."""
    bare = symbols.Symbol(name, 0, 0).bare
    tail = "-".join(bare.split("::")[-2:])
    return re.sub(r"[^A-Za-z0-9_.-]+", "_", tail).strip("_") or "range"


def run_dir(root: Path, tag: str) -> Path:
    """A fresh <root>/<date>-<sha>-<tag>, numbered when that run already exists."""
    stem = f"{datetime.datetime.now(tz=datetime.UTC).astimezone().date().isoformat()}-{git_sha()}-{tag}"
    out = root / stem
    n = 2
    while out.exists():
        out = root / f"{stem}-{n}"
        n += 1
    out.mkdir(parents=True)
    return out


def strip_debug(elf: Path, dest: Path) -> None:
    """Copy the ELF without its debug sections (the symbol table stays): a 5 MB copy, not 45."""
    for tool in OBJCOPY_CANDIDATES:
        try:
            subprocess.run([tool, "--strip-debug", str(elf), str(dest)], check=True)
            return
        except (OSError, subprocess.CalledProcessError):
            continue
    shutil.copyfile(elf, dest)


def ranges_for(args: argparse.Namespace) -> list[tuple[str, int, int]]:
    out = []
    if args.function:
        syms = symbols.read_symbols(args.elf)
        for name in args.function:
            s = symbols.lookup(syms, name)
            out.append((s.name, s.start, s.end))
    for text in args.range:
        a, _, b = text.partition("-")
        out.append((text, int(a, 0), int(b, 0)))
    if args.text:
        section = elf.Elf(args.elf).section(".text")
        if section is None:
            raise LookupError(f"{args.elf} has no .text section")
        out.append(("text", *section))
    return out


def capture_args(
    args: argparse.Namespace,
    ranges: list[tuple[str, int, int]],
    elf: str,
    script: str,
    out: str,
) -> list[str]:
    cmd = [
        "--elf",
        elf,
        "--script",
        script,
        "--out",
        out,
        "--timeout",
        str(args.timeout),
    ]
    for _, lo, hi in ranges:
        cmd += ["--range", f"0x{lo:08X}-0x{hi:08X}"]
    for pattern in args.until:
        cmd += ["--until", pattern]
    for command in args.exec:
        cmd += ["--exec", command]
    if args.speed:
        cmd += ["--speed", str(args.speed)]
    return cmd


def probe_host(host: str) -> str:
    """The ssh destination of the probe's Pi; its user is pi unless given."""
    return host if "@" in host else f"pi@{host}"


def run_remote(
    args: argparse.Namespace, ranges: list[tuple[str, int, int]], out: Path
) -> tuple[int, int]:
    """Capture and decode on args.host; return the two exit codes."""
    host = probe_host(args.host)
    remote = f"/tmp/deluge_trace/{out.name}"

    def ssh(command: str, **kw) -> subprocess.CompletedProcess:
        return subprocess.run(["ssh", host, command], check=False, **kw)

    # The rig's JLinkRemoteServer holds the probe: while it runs, the DLL the capture opens on the Pi reads no RTT, so
    # the run never sees the app's first line. The rig's lock is held, so no other run is using the server.
    if not rig.stop(host):
        print(
            f"deluge_trace: cannot stop the JLinkRemoteServer on {host}, which keeps RTT from the capture",
            file=sys.stderr,
        )
        return 3, 3
    try:
        return capture_remote(args, ranges, out, host, remote, ssh)
    finally:
        # The other rig tools go through the server; start it again while the lock is still held.
        if not rig.restart(host):
            print(
                f"deluge_trace: the JLinkRemoteServer on {host} did not start again: run tools/rig.py restart",
                file=sys.stderr,
            )


def capture_remote(
    args, ranges, out: Path, host: str, remote: str, ssh
) -> tuple[int, int]:
    """run_remote's copy, capture, decode and pull, with the server stopped."""
    with tempfile.TemporaryDirectory() as tmp:
        stripped = Path(tmp) / "deluge.elf"
        strip_debug(Path(args.elf), stripped)
        if ssh(f"mkdir -p {shlex.quote(remote)}/tool").returncode:
            print(f"deluge_trace: cannot reach {host}", file=sys.stderr)
            return 3, 3
        files = [str(f) for f in probe_side_files()] + [str(args.script)]
        subprocess.run(["scp", "-q", *files, f"{host}:{remote}/tool/"], check=True)
        subprocess.run(
            ["scp", "-q", str(stripped), f"{host}:{remote}/deluge.elf"], check=True
        )
    cap = capture_args(
        args, ranges, "deluge.elf", "tool/" + Path(args.script).name, "out"
    )
    code = ssh(
        f"cd {shlex.quote(remote)} && python3 tool/capture.py {shlex.join(cap)}"
    ).returncode
    dcode = EXIT_DECODE
    if code in (0, 1, 2):
        dcode = ssh(
            f"cd {shlex.quote(remote)} && python3 tool/decode.py out --elf deluge.elf"
        ).returncode
    pull = subprocess.run(
        [
            "ssh",
            host,
            f"tar -C {shlex.quote(remote)}/out --exclude='{PULL_EXCLUDE}' -cf - .",
        ],
        capture_output=True,
        check=False,
    )
    if pull.returncode == 0:
        subprocess.run(
            ["tar", "-C", str(out), "-xf", "-"], input=pull.stdout, check=True
        )
    if not args.keep_remote:
        ssh(f"rm -rf {shlex.quote(remote)}")
    return code, dcode


def run_local(
    args: argparse.Namespace, ranges: list[tuple[str, int, int]], out: Path
) -> tuple[int, int]:
    cap = capture_args(args, ranges, str(args.elf), str(args.script), str(out))
    code = subprocess.run(
        [sys.executable, str(HERE / "capture.py"), *cap], check=False
    ).returncode
    dcode = EXIT_DECODE
    if code in (0, 1, 2):
        dcode = subprocess.run(
            [sys.executable, str(HERE / "decode.py"), str(out), "--elf", str(args.elf)],
            check=False,
        ).returncode
    return code, dcode


def cmd_run(args: argparse.Namespace) -> int:
    if not Path(args.elf).exists():
        print(f"deluge_trace: no such ELF {args.elf}", file=sys.stderr)
        return 4
    if not Path(args.script).exists():
        print(f"deluge_trace: no JLinkScript at {args.script}", file=sys.stderr)
        return 4
    try:
        ranges = ranges_for(args)
    except (LookupError, ValueError, RuntimeError) as e:
        print(f"deluge_trace: {e}", file=sys.stderr)
        return 4
    if not 1 <= len(ranges) <= 4:
        print("deluge_trace: give one to four --function or --range", file=sys.stderr)
        return 4
    out = run_dir(Path(args.out), slug(ranges[0][0]))
    for name, lo, hi in ranges:
        print(f"deluge_trace: {name}: 0x{lo:08X}-0x{hi:08X}", file=sys.stderr)
    try:
        with rig_lock.hold(
            None if args.local else probe_host(args.host),
            f"deluge_trace {ranges[0][0]}",
            args.wait,
        ):
            code, dcode = (run_local if args.local else run_remote)(args, ranges, out)
    except (rig_lock.RigBusy, rig_lock.RigLockError) as exc:
        print(f"deluge_trace: {exc}", file=sys.stderr)
        return rig_lock.EXIT_BUSY
    print(f"deluge_trace: results in {out}", file=sys.stderr)
    if code not in (0, 1, 2):
        return code
    if dcode != 0 or not (out / "decode.txt").exists():
        print(
            "deluge_trace: the decode failed; the raw capture is kept", file=sys.stderr
        )
        return EXIT_DECODE
    if args.profile:
        trace_profile.main(
            [str(out), "--elf", str(args.elf)]
            + (["--focus", args.focus] if args.focus else [])
        )
    else:
        report.main([str(out), "--elf", str(args.elf)])
    return code


def cmd_report(args: argparse.Namespace) -> int:
    return report.main([args.run, "--elf", args.elf])


def cmd_profile(args: argparse.Namespace) -> int:
    extra = ["--focus", args.focus] if args.focus else []
    return trace_profile.main(
        [args.run, "--elf", args.elf, "--top", str(args.top), *extra]
    )


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="PTM instruction trace of a function on the Deluge."
    )
    sub = ap.add_subparsers(dest="command", required=True)
    run = sub.add_parser("run", help="capture, decode and report")
    run.add_argument("--elf", required=True, help="the RAM-linked image (unstripped)")
    run.add_argument(
        "--function",
        action="append",
        default=[],
        metavar="NAME",
        help="a function to trace, demangled, with or without its parameters (repeatable, up to 4)",
    )
    run.add_argument(
        "--range",
        action="append",
        default=[],
        metavar="START-END",
        help="a raw range [START, END)",
    )
    rig_lock.add_argument(run)
    where = run.add_mutually_exclusive_group()
    where.add_argument(
        "--host",
        default=os.environ.get("DELUGE_PROBE_HOST"),
        help="ssh host with the J-Trace (default $DELUGE_PROBE_HOST)",
    )
    where.add_argument(
        "--local", action="store_true", help="the J-Trace is on this machine"
    )
    run.add_argument(
        "--timeout", type=float, default=120.0, help="seconds to let the image run"
    )
    run.add_argument(
        "--until",
        action="append",
        default=[],
        metavar="RE",
        help="RTT line that ends the run",
    )
    run.add_argument(
        "--exec",
        action="append",
        default=[],
        metavar="CMD",
        help="a J-Link command string",
    )
    run.add_argument(
        "--text",
        action="store_true",
        help="trace the whole .text section (for --profile)",
    )
    run.add_argument(
        "--profile",
        action="store_true",
        help="report a function-level profile instead of per-instruction timing",
    )
    run.add_argument(
        "--focus",
        metavar="RE",
        help="with --profile: break down the time under these functions",
    )
    run.add_argument("--speed", type=int, help="SWD clock, kHz")
    run.add_argument(
        "--script", default=str(DEFAULT_SCRIPT), help="rza1_debug.JLinkScript"
    )
    run.add_argument("--out", default=str(DEFAULT_OUT), help="where run directories go")
    run.add_argument(
        "--keep-remote",
        action="store_true",
        help="leave the scratch directory on the host",
    )
    run.set_defaults(func=cmd_run)
    rep = sub.add_parser("report", help="re-run the report over a run directory")
    rep.add_argument("run")
    rep.add_argument("--elf", required=True)
    rep.set_defaults(func=cmd_report)
    prof = sub.add_parser("profile", help="function-level profile of a run directory")
    prof.add_argument("run")
    prof.add_argument("--elf", required=True)
    prof.add_argument("--focus", metavar="RE")
    prof.add_argument("--top", type=int, default=40)
    prof.set_defaults(func=cmd_profile)
    args = ap.parse_args(argv)
    if getattr(args, "local", True) is False and not args.host:
        ap.error("run needs --host, $DELUGE_PROBE_HOST or --local")
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
