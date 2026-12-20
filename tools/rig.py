#!/usr/bin/env python3
"""Look after the J-Trace rig: restart its remote server, park the panel dark, stop the server, say who has it.

Usage:
    tools/rig.py restart [--host HOST]
    tools/rig.py park    [--host HOST] [--elf .superpowers/bench-park.elf]
    tools/rig.py stop    [--host HOST]
    tools/rig.py status  [--host HOST]

The probe hangs off a Raspberry Pi (`--host`, an ssh destination, `$DELUGE_PROBE_HOST` by default) that runs
JLinkRemoteServerCLExe; tools/deluge_jlink.py and tools/stream_bench.py reach the probe through it
(`--select IP=<address>`, the host without its user: see `probe_address`).

restart  stops any running server, connects once with JLinkExe (which recovers a probe a previous
         session left wedged), and starts a fresh server detached from the ssh session.
park     restarts, then boots the park image through tools/dsp_bench.py, which leaves the pads and
         display dark; done only once the run records the device's BENCH-PARKED event, and it retries a few
         times until then.
stop     stops the server, so the probe is free for a local session and the rig idles.
status   says whether a run holds the rig's lock (tools/rig_lock.py), and which; needs nothing of it.

The other actions hold the lock while they run, and are refused while another run does (--wait waits).

Exit codes: 0 done, or free; 1 the host could not be reached or the step failed after its retries; 75 the rig is held.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rig_lock

REPO = Path(__file__).resolve().parent.parent
DEFAULT_HOST = os.environ.get("DELUGE_PROBE_HOST")
DEFAULT_PARK = REPO / ".superpowers" / "bench-park.elf"
SERVER = "JLinkRemoteServerCLExe"
DEVICE = "R7S721020"

# Run on the Pi. `pidof` matches the executable's name exactly, so this never matches the shell
# running it (a `pgrep -f` pattern does, and kills the ssh session).
STOP = f"for p in $(pidof {SERVER}); do kill $p; done; sleep 1"
CONNECT = (
    f"printf 'connect\\nexit\\n' | timeout 20 JLinkExe -device {DEVICE} -if SWD -speed 4000 "
    "-autoconnect 1 > /tmp/jlinkexe.log 2>&1"
)
START = f"setsid nohup {SERVER} -Port 19020 > /tmp/jlinkremote.log 2>&1 < /dev/null & sleep 2"


def probe_address(host: str) -> str:
    """The address J-Link selects the remote probe by: the ssh destination without its user."""
    return host.rpartition("@")[2]


def ssh(host: str, script: str, timeout: float = 60) -> subprocess.CompletedProcess:
    """Run `script` on `host`; stdin is closed so a backgrounded server cannot hold the session."""
    return subprocess.run(
        ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", host, script],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        timeout=timeout,
        check=False,
    )


def restart(host: str) -> bool:
    """Stops any server, recovers the probe with one JLinkExe connect, and starts a server."""
    try:
        return ssh(host, f"{STOP}; {CONNECT}; {START}").returncode == 0
    except subprocess.TimeoutExpired:
        return False


def stop(host: str) -> bool:
    """Stops the server; true once none is running."""
    try:
        done = ssh(host, f"{STOP}; pidof {SERVER} || echo stopped")
    except subprocess.TimeoutExpired:
        return False
    return "stopped" in done.stdout


def parked_in(out: str) -> bool:
    """Whether the dsp_bench result written to `out` records the device's BENCH-PARKED event."""
    for result in Path(out).glob("*.json"):
        try:
            if json.loads(result.read_text())["meta"]["parked"]:
                return True
        except (OSError, ValueError, KeyError, TypeError):
            continue
    return False


def park(host: str, elf: Path, tries: int = 3) -> bool:
    """Boots the park image, which leaves the panel dark; retries a dropped connection or a run that
    ended without the device's BENCH-PARKED event."""
    # Imported here: the PTM trace tool imports this module from its own directory, where `deluge_trace` names its
    # script, not the package deluge_jlink imports from.
    import deluge_events
    import deluge_jlink

    # dsp_bench reads the parked event from the event stream; an image from before the stream parks unseen.
    if not deluge_events.streams_events(elf, deluge_jlink.DEFAULT_NM):
        print(
            f"rig: {elf} writes no event stream, so its parking cannot be seen: replace it with any DSP-bench image "
            "built since the stream (tools/bench_image.py --no-bench --define DELUGE_DSP_BENCH=ON)",
            file=sys.stderr,
        )
        return False
    for attempt in range(tries):
        if not restart(host):
            time.sleep(10)
            continue
        with tempfile.TemporaryDirectory() as out:
            proc = subprocess.run(
                [
                    sys.executable,
                    str(REPO / "tools" / "dsp_bench.py"),
                    "--elf",
                    str(elf),
                    "--select",
                    f"IP={probe_address(host)}",
                    "--timeout",
                    "100",
                    "--out",
                    out,
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            done = proc.returncode == 0 and parked_in(out)
        if done:
            return True
        if attempt + 1 < tries:
            time.sleep(10)
    return False


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Look after the J-Trace rig.")
    ap.add_argument("action", choices=("restart", "park", "stop", "status"))
    ap.add_argument(
        "--host",
        default=DEFAULT_HOST,
        required=DEFAULT_HOST is None,
        help="ssh destination of the probe's Pi (default $DELUGE_PROBE_HOST)",
    )
    ap.add_argument("--elf", type=Path, default=DEFAULT_PARK, help="the park image")
    rig_lock.add_argument(ap)
    args = ap.parse_args(argv)
    if args.action == "status":
        return report_status(args.host)
    return rig_lock.guarded(
        args.host, f"rig {args.action}", args.wait, lambda: act(args)
    )


def report_status(host: str) -> int:
    try:
        holder = rig_lock.status(host)
    except rig_lock.RigLockError as exc:
        print(f"rig: {exc}", file=sys.stderr)
        return 1
    print(f"rig: held by {holder}" if holder else "rig: free")
    return rig_lock.EXIT_BUSY if holder else 0


def act(args: argparse.Namespace) -> int:
    if args.action == "restart":
        ok = restart(args.host)
    elif args.action == "park":
        ok = park(args.host, args.elf)
    else:
        ok = stop(args.host)
    print(f"rig: {args.action} {'done' if ok else 'FAILED'}", file=sys.stderr)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
