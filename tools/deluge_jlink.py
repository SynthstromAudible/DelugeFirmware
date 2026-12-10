#!/usr/bin/env python3
"""deluge_jlink.py -- load, run, and capture RTT from the Deluge via SEGGER J-Link.

A backend-for-backend mirror of deluge_run.py (which wraps `probe-rs run`): same arguments, same exit
codes, same JSON shape, so the two are interchangeable in scripts and CI. Use this one when probe-rs is
suspect -- notably to A/B the boot-hang rate and the apparent slowness while a debugger is attached,
since the two backends differ in how they reset the core and how hard they poll RTT.

The load goes through the app-loader's menu (tools/probe_load.py). The probe asks the next boot to hold,
resets the board, waits for the loader's answer, writes the ELF's segments through the uncached mirror (SRAM
ones into the loader's staging window), and requests the launch. The loader starts SDRAM and does the
trampoline's cache maintenance. The JLinkScript's halt-only reset is no longer what starts the image. Before
the reset a preflight reads the trace-pin state (probe_load.preflight): pins that hold the SPI flash are
cleared, or the load is refused with the reason; a loader that never holds is diagnosed from the core's state.
After the launch request gdb resumes the core, which the load leaves halted, and RTT is attached.

Two traps this deliberately avoids, both learned the hard way:

  * It sets NO breakpoints. A gdb that dies mid-setup leaves a HARDWARE breakpoint comparator armed in
    the Cortex-A9 debug unit, and the JLinkScript's halt-only reset never clears it -- so it fires as a
    bogus SIGTRAP at a shifted address on every subsequent load until the board is power-cycled.
  * It passes the RTT control-block address explicitly instead of relying on a scan. The block lives in
    the UNCACHED SDRAM alias (0x602Exxxx) because the D-cache covers SRAM and a cached block reads stale
    over the MEM-AP; that address is outside the ranges J-Link scans by default.

Exit codes (identical to deluge_run.py):
    0  --until matched, or the run completed within the timeout with no --until given
    1  --fail-on matched
    2  timed out before any --until matched
    3  probe/load/attach error
    4  usage error
and, its own:
    75 another run holds the rig's lock (tools/rig_lock.py; --wait waits for it)
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from dataclasses import asdict, dataclass, field
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import probe_load
import rig_lock
from deluge_trace.elf import Elf

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# The toolchain ./dbt uses: DBT_TOOLCHAIN_PATH's when set (a worktree shares its clone's), else the one in the checkout.
TOOLCHAIN = os.path.join(
    os.environ.get("DBT_TOOLCHAIN_PATH") or REPO, "toolchain/current"
)
DEFAULT_DEVICE = "R7S721020"
DEFAULT_INTERFACE = "swd"
DEFAULT_SPEED = "4000"
DEFAULT_GDB = os.path.join(TOOLCHAIN, "arm-none-eabi-gcc/bin/arm-none-eabi-gdb")
DEFAULT_NM = os.path.join(TOOLCHAIN, "arm-none-eabi-gcc/bin/arm-none-eabi-nm")
# The SDK's halt-only reset script: DELUGE_JLINKSCRIPT when set (e.g. the pinned SDK's cargo checkout), else a local
# deluge-sdk clone beside this one.
DEFAULT_JLINKSCRIPT = os.environ.get("DELUGE_JLINKSCRIPT") or os.path.expanduser(
    "~/GitHub/deluge-sdk/rza1_debug.JLinkScript"
)
# The Linux CLI binary is JLinkGDBServerCLExe; note ./dbt debug -j looks for JLinkGDBServerCL (no Exe)
# and falls back to a Windows path, so it does not work here.
SERVER_CANDIDATES = ("JLinkGDBServerCLExe", "JLinkGDBServerCL")
GDB_PORT = 3333
RTT_PORT = 19021

# Lines the GDB server prints about itself, kept out of the captured RTT so `rtt` is purely target output.
SERVER_NOISE = re.compile(
    r"^(SEGGER|Process:|Firmware:|Hardware:|S/N:|Feature|Checking|Target voltage|Listening)"
)
# The same, on the RTT telnet stream: the server greets a new reader with a banner, and reports a
# refusal there if another reader still holds the channel. Neither came from the target.
RTT_NOISE = re.compile(r"^(SEGGER J-Link|Process:|ERROR: Connection refused)")


@dataclass
class Result:
    backend: str = "jlink"
    elf: str = ""
    chip: str = ""
    flashed: bool = False
    exit: str = ""  # pattern | fail | timeout | probe-error | completed
    rtt_address: str | None = None
    matched: str | None = None
    matched_line: str | None = None
    elapsed: float = 0.0
    returncode: int | None = None
    rtt: list[str] = field(default_factory=list)
    probe_log: list[str] = field(default_factory=list)
    error: str | None = None


def find_server(explicit: str | None) -> str | None:
    if explicit:
        return shutil.which(explicit) or (
            explicit if os.path.exists(explicit) else None
        )
    for name in SERVER_CANDIDATES:
        found = shutil.which(name)
        if found:
            return found
    return None


def rtt_address(elf: str, nm: str) -> str | None:
    """Read _SEGGER_RTT out of the ELF. Explicit beats scanning -- see the module docstring."""
    try:
        out = subprocess.run(
            [nm, elf], capture_output=True, text=True, check=False
        ).stdout
    except OSError:
        return None
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == "_SEGGER_RTT":
            return "0x" + parts[0]
    return None


def wait_for_port_listening(port: int, deadline: float) -> bool:
    """Wait until something listens on `port`, read from /proc rather than by connecting."""
    hex_port = f":{port:04X}"
    while time.time() < deadline:
        for table in ("/proc/net/tcp", "/proc/net/tcp6"):
            try:
                rows = Path(table).read_text().splitlines()[1:]
            except OSError:
                continue
            # Column 1 is local_address:port; state 0A is LISTEN.
            if any(
                r.split()[1].endswith(hex_port) and r.split()[3] == "0A" for r in rows
            ):
                return True
        time.sleep(0.2)
    return False


def wait_for_server_line(
    text: str, log: list[str], server: subprocess.Popen, deadline: float
) -> bool:
    """Wait until the GDB server has printed a line containing `text`."""
    while time.time() < deadline and server.poll() is None:
        if any(text in line for line in list(log)):
            return True
        time.sleep(0.2)
    return False


def wait_for_port(port: int, deadline: float) -> bool:
    while time.time() < deadline:
        with socket.socket() as probe:
            probe.settimeout(0.5)
            try:
                probe.connect(("127.0.0.1", port))
                return True
            except OSError:
                time.sleep(0.2)
    return False


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description="Load, run and capture RTT from the Deluge via J-Link."
    )
    ap.add_argument("elf", help="path to the ELF to load and run")
    ap.add_argument(
        "--timeout",
        type=float,
        default=60.0,
        help="wall-clock seconds before giving up",
    )
    ap.add_argument(
        "--until",
        action="append",
        default=[],
        metavar="RE",
        help="stop with exit 0 as soon as an RTT line matches (repeatable)",
    )
    ap.add_argument(
        "--fail-on",
        action="append",
        default=[],
        metavar="RE",
        help="stop with exit 1 as soon as an RTT line matches (repeatable)",
    )
    ap.add_argument(
        "--max-lines",
        type=int,
        default=100000,
        help="stop capturing after this many RTT lines",
    )
    ap.add_argument(
        "--json", action="store_true", help="emit the machine-readable result on stdout"
    )
    ap.add_argument(
        "--quiet", action="store_true", help="do not stream RTT to stderr as it arrives"
    )
    ap.add_argument(
        "--no-load",
        action="store_true",
        help="attach to the running target without loading",
    )
    ap.add_argument("--device", default=DEFAULT_DEVICE)
    ap.add_argument("--interface", default=DEFAULT_INTERFACE)
    ap.add_argument("--speed", default=DEFAULT_SPEED)
    ap.add_argument("--jlinkscript", default=DEFAULT_JLINKSCRIPT)
    ap.add_argument("--gdb", default=DEFAULT_GDB)
    ap.add_argument("--server", default=None, help="path to JLinkGDBServerCLExe")
    ap.add_argument(
        "--select",
        default=None,
        metavar="SEL",
        help="the GDB server's -select, e.g. IP=HOST for a probe behind JLinkRemoteServer",
    )
    ap.add_argument(
        "--rtt-address", default=None, help="override the _SEGGER_RTT address"
    )
    ap.add_argument(
        "--paint",
        action="append",
        default=[],
        type=probe_load.parse_paint,
        metavar="ADDR:LEN:WORD",
        help="fill LEN bytes at ADDR with the 32-bit WORD before the image runs, e.g. a stack paint (repeatable;"
        " ignored with --no-load)",
    )
    rig_lock.add_argument(ap)
    return ap


class TargetError(ConnectionError):
    """The target could not be started: an exit code, its kind and why. A link failure: the probe, its server
    or the network to it."""

    def __init__(self, code: int, kind: str, message: str):
        super().__init__(message)
        self.code, self.kind = code, kind


@dataclass
class Target:
    """A loaded, running target: the GDB server, gdb and its script, until `close`."""

    srv: subprocess.Popen
    gdb: subprocess.Popen
    gdb_script: str
    deadline: float
    files: Path

    def connect_rtt(self, deadline: float) -> socket.socket:
        """Connects to the RTT telnet port, retrying until `deadline`: the server drops a connection until
        the control block is discoverable."""
        while True:
            try:
                return socket.create_connection(("127.0.0.1", RTT_PORT), timeout=1.0)
            except OSError:
                if time.time() >= deadline:
                    raise
                time.sleep(0.5)

    def close(self) -> None:
        """Stops gdb and the server, SIGINT first so gdb detaches the core cleanly and leaves the firmware
        running."""
        for proc in (self.gdb, self.srv):
            try:
                proc.send_signal(signal.SIGINT)
            except OSError:
                pass
        time.sleep(0.5)
        for proc in (self.gdb, self.srv):
            if proc.poll() is None:
                proc.kill()
        if os.path.exists(self.gdb_script):
            os.unlink(self.gdb_script)
        shutil.rmtree(self.files, ignore_errors=True)


def gdb_script(
    elf, paints: list[probe_load.Paint], rtt_addr: str, files: Path
) -> list[str]:
    """The gdb script after `target extended-remote`: the load through the loader's menu, then RTT, then run.

    The load leaves the core halted after the launch request, so the final `continue` is what lets the loader
    see it."""
    return probe_load.jlink_commands(probe_load.plan(elf, paints), files) + [
        f"monitor exec SetRTTAddr {rtt_addr}",
        "continue",
    ]


_PROBE_LINE = re.compile(
    r"^deluge-probe-load: (\w+) = (0x[0-9a-fA-F]+|\d+)\s*$", re.MULTILINE
)


def parse_reads(lines: list[str]) -> dict[str, int]:
    """The `deluge-probe-load: <name> = <value>` lines gdb printed: names are `pc`, `cpsr` or an address as
    printf's `%#x` writes it. The last value of a name wins."""
    return {m[1]: int(m[2], 0) for m in _PROBE_LINE.finditer("\n".join(lines))}


def _read(reads: dict[str, int], addr: int) -> int:
    return reads.get(f"{addr:#x}", reads.get(f"{addr:x}", 0))


def diagnose_never_held(lines: list[str]) -> str | None:
    """The diagnosis for a gdb transcript in which the loader never held, or None when it did not report that."""
    if not any("deluge-probe-load: the loader never held" in ln for ln in lines):
        return None
    reads = parse_reads(lines)
    words = [
        _read(reads, probe_load.XIP_BASE + 4 * i)
        for i in range(probe_load._VECTOR_WORDS)
    ]
    return probe_load.diagnose_hold_timeout(
        reads.get("pc", 0),
        reads.get("cpsr", 0),
        _read(reads, probe_load.ICEREG_JTTRCSEL),
        words,
        _read(reads, probe_load.MAILBOX + probe_load.MIRROR),
    )


def preflight_load(run_gdb) -> None:
    """Check the trace pins before the hold-and-reset; raises TargetError when the board cannot boot the loader.

    `run_gdb(commands)` runs gdb commands in a session on the target and returns its output lines. A set
    TRCMUX_SEL is cleared once and the reads repeated."""
    prologue = ["monitor halt"]

    def look(cleared: bool, extra: list[str]) -> probe_load.Preflight:
        reads = parse_reads(
            run_gdb(prologue + extra + probe_load.preflight_reads_jlink())
        )
        return probe_load.preflight(
            _read(reads, probe_load.ICEREG_JTTRCSEL),
            _read(reads, probe_load.XIP_BASE),
            cleared=cleared,
        )

    verdict = look(False, [])
    if verdict.action is probe_load.Action.CLEAR:
        verdict = look(True, probe_load.clear_trcmux_jlink())
    if verdict.action is probe_load.Action.REFUSE:
        raise TargetError(3, "probe-error", verdict.message)


def run_gdb_batch(gdb: str, commands: list[str], files: Path) -> list[str]:
    """Runs `commands` in a short gdb session and returns its output lines; the server stays up between
    sessions."""
    path = files / "session.gdb"
    path.write_text("\n".join(commands) + "\nquit\n")
    out = subprocess.run(
        [gdb, "-q", "-batch", "-x", str(path)],
        capture_output=True,
        text=True,
        stdin=subprocess.DEVNULL,
        check=False,
    )
    return (out.stdout + out.stderr).splitlines()


def start_target(args: argparse.Namespace, res: Result, started: float) -> Target:
    """Starts the GDB server, loads and runs the ELF (no breakpoints; RAM only), and waits for the RTT
    port; raises TargetError when any step fails."""
    if not os.path.exists(args.elf):
        raise TargetError(4, "usage", f"no such ELF: {args.elf}")
    server = find_server(args.server)
    if not server:
        raise TargetError(4, "usage", "JLinkGDBServerCLExe not found on PATH")
    if not os.path.exists(args.gdb):
        raise TargetError(4, "usage", f"gdb not found: {args.gdb}")

    addr = args.rtt_address or rtt_address(args.elf, DEFAULT_NM)
    if not addr:
        raise TargetError(
            4, "usage", "could not read _SEGGER_RTT from the ELF; pass --rtt-address"
        )
    res.rtt_address = addr

    server_cmd = [
        server,
        "-if",
        args.interface,
        "-device",
        args.device,
        "-endian",
        "little",
        "-speed",
        args.speed,
        "-nogui",
        "-port",
        str(GDB_PORT),
        "-rtttelnetport",
        str(RTT_PORT),
    ]
    if args.jlinkscript:
        # Without it the probe's reset asserts nRESET, and the ROM bootloader runs instead of the loaded image.
        if not os.path.exists(args.jlinkscript):
            sys.exit(
                f"no J-Link script at {args.jlinkscript}: set DELUGE_JLINKSCRIPT or pass --jlinkscript"
            )
        server_cmd += ["-jlinkscriptfile", args.jlinkscript]
    if args.select:
        server_cmd += ["-select", args.select]

    srv = subprocess.Popen(
        server_cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
    )

    def drain_server() -> None:
        assert srv.stdout is not None
        for line in iter(srv.stdout.readline, ""):
            line = line.rstrip()
            if line and not SERVER_NOISE.match(line):
                res.probe_log.append(line)

    threading.Thread(target=drain_server, daemon=True).start()

    deadline = started + args.timeout
    # Wait for the server to say it is ready rather than probing its port: a probe connection is a
    # GDB client to the server, and through a remote J-Link the server is still closing it when GDB
    # connects, which breaks GDB's handshake (QStartNoAckMode conflicting enabled responses).
    # "Connected to target" is the last whole line before the server listens: its "Waiting for GDB
    # connection..." has no newline, so it never reaches a line reader.
    if not wait_for_server_line("Connected to target", res.probe_log, srv, deadline):
        srv.kill()
        raise TargetError(
            3, "probe-error", "J-Link GDB server never connected to the target"
        )
    if not wait_for_port_listening(GDB_PORT, deadline):
        srv.kill()
        raise TargetError(3, "probe-error", "J-Link GDB server never opened its port")

    load_dir = Path(tempfile.mkdtemp(prefix="deluge-probe-load-"))
    header = [
        "set pagination off",
        "set confirm off",
        f"target extended-remote :{GDB_PORT}",
    ]
    script = list(header)
    if args.no_load:
        script += [f"monitor exec SetRTTAddr {addr}", "continue"]
    else:
        try:
            script += gdb_script(Elf(args.elf), args.paint, addr, load_dir)
            preflight_load(
                lambda cmds: run_gdb_batch(args.gdb, header + cmds, load_dir)
            )
        except (probe_load.PlanError, ValueError) as exc:
            srv.kill()
            raise TargetError(
                4, "usage", f"cannot load through the loader: {exc}"
            ) from exc
        except TargetError:
            srv.kill()
            raise

    with tempfile.NamedTemporaryFile("w", suffix=".gdb", delete=False) as handle:
        handle.write("\n".join(script) + "\n")
        gdb_script_path = handle.name

    gdb = subprocess.Popen(
        [args.gdb, "-q", "-x", gdb_script_path, args.elf],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        stdin=subprocess.DEVNULL,
    )

    def drain_gdb() -> None:
        assert gdb.stdout is not None
        for line in iter(gdb.stdout.readline, ""):
            line = line.rstrip()
            if line:
                res.probe_log.append(line)
                if "deluge-probe-load: launch requested" in line:
                    res.flashed = True

    threading.Thread(target=drain_gdb, daemon=True).start()

    # Wait for the launch request before touching RTT. The GDB server opens port 19021 at startup
    # whether or not a control block exists, so connecting early yields the banner and an immediate
    # close -- and the block is only valid once the image runs and rtt-target has initialised it.
    if not args.no_load:
        while time.time() < deadline and not res.flashed and gdb.poll() is None:
            time.sleep(0.25)
        if not res.flashed:
            gdb.wait(timeout=5) if gdb.poll() is not None else gdb.kill()
            srv.kill()
            time.sleep(0.2)
            raise TargetError(
                3,
                "probe-error",
                diagnose_never_held(res.probe_log)
                or "the launch was never requested (the load did not finish)",
            )
    if not wait_for_port(RTT_PORT, min(deadline, time.time() + 30)):
        gdb.kill()
        srv.kill()
        raise TargetError(3, "probe-error", "J-Link RTT telnet port never opened")
    return Target(srv, gdb, gdb_script_path, deadline, load_dir)


def main() -> int:
    args = build_parser().parse_args()
    return rig_lock.guarded(
        rig_lock.host_of(args.select),
        f"deluge_jlink {os.path.basename(args.elf)}",
        args.wait,
        lambda: run(args),
    )


def run(args: argparse.Namespace) -> int:
    res = Result(elf=args.elf, chip=args.device)
    started = time.time()

    def finish(code: int, exit_kind: str, error: str | None = None) -> int:
        res.exit = exit_kind
        res.error = error
        res.elapsed = round(time.time() - started, 3)
        if args.json:
            print(json.dumps(asdict(res), indent=2))
        elif error:
            print(f"deluge_jlink: {exit_kind} -- {error}", file=sys.stderr)
        else:
            print(
                f"deluge_jlink: {exit_kind} in {res.elapsed}s, {len(res.rtt)} RTT line(s)",
                file=sys.stderr,
            )
        return code

    try:
        target = start_target(args, res, started)
    except TargetError as exc:
        return finish(exc.code, exc.kind, str(exc))
    deadline = target.deadline

    untils = [re.compile(p) for p in args.until]
    fails = [re.compile(p) for p in args.fail_on]
    outcome: tuple[int, str] | None = None

    try:
        rtt = socket.create_connection(("127.0.0.1", RTT_PORT), timeout=1.0)
        buf = ""
        while time.time() < deadline and len(res.rtt) < args.max_lines:
            try:
                chunk = rtt.recv(4096)
            except TimeoutError:
                continue
            if not chunk:
                # The server drops the connection until the control block is discoverable. Reconnect
                # instead of treating it as end-of-stream, or a slow boot looks like a dead target.
                rtt.close()
                time.sleep(0.5)
                if time.time() >= deadline:
                    break
                try:
                    rtt = socket.create_connection(("127.0.0.1", RTT_PORT), timeout=1.0)
                except OSError:
                    break
                continue
            if True:
                buf += chunk.decode("utf-8", "replace")
                while "\n" in buf:
                    line, buf = buf.split("\n", 1)
                    line = line.rstrip("\r")
                    if not line:
                        continue
                    if RTT_NOISE.match(line):
                        res.probe_log.append(line)
                        continue
                    res.rtt.append(line)
                    if not args.quiet:
                        print(line, file=sys.stderr, flush=True)
                    for pat in fails:
                        if pat.search(line):
                            res.matched, res.matched_line = pat.pattern, line
                            outcome = (1, "fail")
                            break
                    if outcome is None:
                        for pat in untils:
                            if pat.search(line):
                                res.matched, res.matched_line = pat.pattern, line
                                outcome = (0, "pattern")
                                break
                    if outcome:
                        break
                if outcome:
                    break
    except OSError as exc:
        outcome = (3, "probe-error")
        res.error = str(exc)

    target.close()

    if outcome:
        return finish(outcome[0], outcome[1], res.error)
    if args.until:
        return finish(2, "timeout")
    return finish(0, "completed")


if __name__ == "__main__":
    sys.exit(main())
