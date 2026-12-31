#!/usr/bin/env python3
"""deluge_jlink.py -- load, run, and capture RTT from the Deluge via SEGGER J-Link.

The capture link for scripts and CI: it stops on --until / --fail-on patterns, or on --until-event /
--fail-on-event names, and reports a JSON result. An image that writes the device's event stream (its ELF has the
build-id note) is read through tools/deluge-events as JSON events: the result keeps every event (`events`, and
--save-events writes them as JSONL) and each one's text line (`rtt`), which the patterns match. An event's name is a
site's or a Rust log message's first word, or `panic` for a panic. --save-stream keeps the raw bytes too.
deluge_run.py only loads and launches.

The load goes through the app-loader's menu (tools/probe_load.py). The probe asks the next boot to hold,
resets the board, waits for the loader's answer, writes the ELF's segments through the uncached mirror (SRAM
ones into the loader's staging window), and requests the launch. The loader starts SDRAM and does the
trampoline's cache maintenance. The image is started by the loader's trampoline, not a reset. The
whole load is one gdb session (probe_load.jlink_commands): before the reset a preflight reads the trace-pin
state (probe_load.preflight), clearing pins that hold the SPI flash or refusing with the reason; a loader that
never holds is diagnosed from the core's state; after the launch request the core runs while the state word is
watched, so a refused request names the loader's code. A launch leaves the core halted; gdb's `continue`
resumes it, and RTT is attached. A refusal detaches first, which leaves the core running.

Two traps this deliberately avoids, both learned the hard way:

  * It sets NO breakpoints. A gdb that dies mid-setup leaves a HARDWARE breakpoint comparator armed in
    the Cortex-A9 debug unit, and the JLinkScript's halt-only reset never clears it -- so it fires as a
    bogus SIGTRAP at a shifted address on every subsequent load until the board is power-cycled.
  * It passes the RTT control-block address explicitly instead of relying on a scan. The block lives in
    the uncached SRAM mirror (0x602Exxxx) because the D-cache covers SRAM and a cached block reads stale
    over the MEM-AP; that address is outside the ranges J-Link scans by default.

Exit codes:
    0  --until or --until-event matched, or the run completed within the timeout with neither given
    1  --fail-on or --fail-on-event matched
    2  timed out before any --until or --until-event matched
    3  probe/load/attach error
    4  usage error
and, its own:
    75 another run holds the rig's lock (tools/rig_lock.py; --wait waits for it)
"""

from __future__ import annotations

import argparse
import codecs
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
import deluge_events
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
# The toolchain ships no GDB: an Arm-capable one from PATH (gdb-multiarch, or a distribution gdb built for all targets).
# Its path, not its name: the session checks that the file exists before it starts.
DEFAULT_GDB = next(
    (
        path
        for g in ("arm-none-eabi-gdb", "gdb-multiarch", "gdb")
        if (path := shutil.which(g))
    ),
    "gdb",
)
DEFAULT_NM = os.path.join(TOOLCHAIN, "atfe/bin/llvm-nm")


def default_jlinkscript(env=os.environ) -> str:
    """The SDK's halt-only reset script: DELUGE_JLINKSCRIPT when set (e.g. the pinned SDK's cargo checkout), else
    the one in a deluge-sdk clone beside this checkout."""
    return env.get("DELUGE_JLINKSCRIPT") or os.path.join(
        os.path.dirname(REPO), "deluge-sdk", "rza1_debug.JLinkScript"
    )


DEFAULT_JLINKSCRIPT = default_jlinkscript()
# The Linux CLI binary is JLinkGDBServerCLExe; note ./dbt debug -j looks for JLinkGDBServerCL (no Exe)
# and falls back to a Windows path, so it does not work here.
SERVER_CANDIDATES = ("JLinkGDBServerCLExe", "JLinkGDBServerCL")
GDB_PORT = 3333


def default_rtt_port(env=os.environ) -> int:
    """The local port the GDB server serves RTT on: DELUGE_RTT_PORT when set (another program on this machine may
    hold SEGGER's 19021), else 19021. Tools that start the server themselves (rig_flash) read it too."""
    value = env.get("DELUGE_RTT_PORT")
    if not value:
        return 19021
    try:
        return int(value)
    except ValueError:
        sys.exit(f"DELUGE_RTT_PORT must be a port number, not {value!r}")


def resolve_rtt_port(flag: int | None, env=os.environ) -> int:
    """--rtt-port when given, else `default_rtt_port`."""
    return flag if flag is not None else default_rtt_port(env)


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
    exit: str = ""  # pattern | event | fail | timeout | probe-error | completed
    rtt_address: str | None = None
    matched: str | None = None
    matched_line: str | None = None
    elapsed: float = 0.0
    returncode: int | None = None
    rtt: list[str] = field(default_factory=list)
    # The decoder's JSON events, when the image writes the event stream.
    events: list[dict] = field(default_factory=list)
    # Each --level channel and the records its CHANNEL-LEVEL answer set; None when no answer came.
    levels: dict[str, int | None] = field(default_factory=dict)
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


def require_free_gdb_port(port: int) -> None:
    """Refuses to start when another program already listens on the GDB port: our server could not bind it, and gdb
    would load the image through that program's server, onto whatever board it drives."""
    if port_listening(port):
        raise TargetError(
            3,
            "probe-error",
            f"local port {port} (the GDB server's) is already in use by another program, perhaps another GDB"
            " server; stop it before a run",
        )


def port_listening(port: int) -> bool:
    """Whether a program on this machine listens on `port`."""
    with socket.socket() as probe:
        probe.settimeout(0.5)
        try:
            probe.connect(("127.0.0.1", port))
        except OSError:
            return False
    return True


def require_free_rtt_port(port: int) -> None:
    """Refuses to start when another program already listens on `port`: the GDB server could not open its RTT
    port, and the run would read that program instead of the target (an image that runs but prints nothing)."""
    if not port_listening(port):
        return
    raise TargetError(
        3,
        "probe-error",
        f"local port {port} is already in use by another program, so the GDB server cannot serve RTT on it;"
        " pass --rtt-port or set DELUGE_RTT_PORT to a free port",
    )


def parse_level(text: str) -> tuple[str, str]:
    """A --level argument, `NAME=LEVEL`."""
    name, _, level = text.partition("=")
    if not name or level not in deluge_events.LEVELS:
        raise argparse.ArgumentTypeError(
            f"{text!r}: NAME=LEVEL, LEVEL one of {', '.join(deluge_events.LEVELS)}"
        )
    return name, level


# What a capture says when the device starts draining its ring to the MIDI debug cable: the cable then takes frames
# the probe would have read.
DRAIN_WARNING = "deluge_jlink: the MIDI debug cable is draining the event ring: this capture misses what the cable takes"

# Seconds between level lines: RTT down 0 holds about two, and the device reads it every 50 ms.
LEVEL_SPACING_S = 0.2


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
        "--until-event",
        action="append",
        default=[],
        metavar="NAME",
        help="stop with exit 0 at the first event of this name (repeatable)",
    )
    ap.add_argument(
        "--fail-on-event",
        action="append",
        default=[],
        metavar="NAME",
        help="stop with exit 1 at the first event of this name; `panic` names a panic, `CONTRACT` a contract violation "
        "(repeatable)",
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
        "--rtt-port",
        type=int,
        default=None,
        help="the local port the GDB server serves RTT on (default: $DELUGE_RTT_PORT, else 19021)",
    )
    ap.add_argument(
        "--save-stream",
        default=None,
        metavar="PATH",
        help="also write the event stream, as the decoder reads it, to this file (tools/deluge-events decodes it)",
    )
    ap.add_argument(
        "--level",
        action="append",
        default=[],
        type=parse_level,
        metavar="NAME=LEVEL",
        help="set a log channel's runtime level once the stream runs (repeatable; levels "
        + ", ".join(deluge_events.LEVELS)
        + "); the result's `levels` says how many records each set",
    )
    ap.add_argument(
        "--save-events",
        default=None,
        metavar="PATH",
        help="also write the decoded events to this file as JSONL (tools/deluge_events.py read_events)",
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
    rtt_port: int

    def connect_rtt(self, deadline: float) -> socket.socket:
        """Connects to the RTT telnet port, retrying until `deadline`: the server drops a connection until
        the control block is discoverable."""
        while True:
            try:
                return socket.create_connection(
                    ("127.0.0.1", self.rtt_port), timeout=1.0
                )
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

    A launch leaves the core halted, so the final `continue` is what lets the image run."""
    return probe_load.jlink_commands(probe_load.plan(elf, paints), files) + [
        f"monitor exec SetRTTAddr {rtt_addr}",
        "continue",
    ]


def gdb_argv(gdb: str, script: str, elf: str, load: bool) -> list[str]:
    """gdb's command line. A load runs without the ELF's symbols: the loader runs from SRAM the image also links
    to, so the image's debug info unwinds the loader's frames wrongly, and gdb unwinds again after every write
    (through a remote J-Link that spins for minutes). An attach gets them: the running image is the ELF."""
    return [gdb, "-q", "-x", script, *([] if load else [elf])]


def load_error(lines: list[str]) -> TargetError:
    """The error for a gdb transcript that never reached probe_load.LAUNCHING_MARKER."""
    return TargetError(3, "probe-error", probe_load.jlink_failure(lines))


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

    args.rtt_port = resolve_rtt_port(args.rtt_port)
    require_free_gdb_port(GDB_PORT)
    require_free_rtt_port(args.rtt_port)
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
        str(args.rtt_port),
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
    load_dir = Path(tempfile.mkdtemp(prefix="deluge-probe-load-"))
    try:
        return _start(args, res, started, addr, srv, load_dir)
    except TargetError:
        srv.kill()
        shutil.rmtree(load_dir, ignore_errors=True)
        raise


def _start(
    args: argparse.Namespace,
    res: Result,
    started: float,
    addr: str,
    srv: subprocess.Popen,
    load_dir: Path,
) -> Target:
    """start_target's steps once the server runs; its caller stops the server and removes `load_dir` when this
    raises."""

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
        raise TargetError(
            3, "probe-error", "J-Link GDB server never connected to the target"
        )
    if not wait_for_port_listening(GDB_PORT, deadline):
        raise TargetError(3, "probe-error", "J-Link GDB server never opened its port")

    header = [
        "set pagination off",
        "set confirm off",
        # The scripts cast with C types; a Rust ELF would otherwise switch gdb to Rust.
        "set language c",
        f"target extended-remote :{GDB_PORT}",
    ]
    script = list(header)
    if args.no_load:
        script += [f"monitor exec SetRTTAddr {addr}", "continue"]
    else:
        try:
            script += gdb_script(Elf(args.elf), args.paint, addr, load_dir)
        except (probe_load.PlanError, ValueError) as exc:
            raise TargetError(
                4, "usage", f"cannot load through the loader: {exc}"
            ) from exc

    gdb_script_path = str(load_dir / "load.gdb")
    Path(gdb_script_path).write_text("\n".join(script) + "\n")

    gdb = subprocess.Popen(
        gdb_argv(args.gdb, gdb_script_path, args.elf, load=not args.no_load),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        stdin=subprocess.DEVNULL,
    )

    gdb_lines: list[str] = []

    def drain_gdb() -> None:
        assert gdb.stdout is not None
        for line in iter(gdb.stdout.readline, ""):
            line = line.rstrip()
            if line:
                gdb_lines.append(line)
                res.probe_log.append(line)
                if probe_load.LAUNCHING_MARKER in line:
                    res.flashed = True

    drain = threading.Thread(target=drain_gdb, daemon=True)
    drain.start()

    # Wait for the loader to take the launch request before touching RTT. The GDB server opens port
    # 19021 at startup whether or not a control block exists, so connecting early yields the banner
    # and an immediate close -- and the block is only valid once the image runs and its event emitter has
    # bound it.
    if not args.no_load:
        while time.time() < deadline and not res.flashed and gdb.poll() is None:
            time.sleep(0.25)
        if not res.flashed:
            # A gdb error aborts the script before its `detach`, and a kill here skips it too: the core may be
            # left halted, which load_error's message says for any transcript that stops short.
            if gdb.poll() is None:
                gdb.kill()
            drain.join(2)
            raise load_error(gdb_lines)
    if not wait_for_port(args.rtt_port, min(deadline, time.time() + 30)):
        gdb.kill()
        raise TargetError(3, "probe-error", "J-Link RTT telnet port never opened")
    return Target(srv, gdb, gdb_script_path, deadline, load_dir, args.rtt_port)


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
                f"deluge_jlink: {exit_kind} in {res.elapsed}s, {len(res.rtt)} RTT line(s), "
                f"{len(res.events)} event(s)",
                file=sys.stderr,
            )
        return code

    # The decoder is built before the probe is touched, so a build that fails leaves nothing running.
    try:
        if deluge_events.streams_events(args.elf, DEFAULT_NM):
            deluge_events.binary()
    except (OSError, subprocess.SubprocessError) as exc:
        return finish(4, "usage", f"cannot build the event decoder: {exc}")

    try:
        target = start_target(args, res, started)
    except TargetError as exc:
        return finish(exc.code, exc.kind, str(exc))
    deadline = target.deadline

    untils = [re.compile(p) for p in args.until]
    fails = [re.compile(p) for p in args.fail_on]
    outcome: tuple[int, str] | None = None

    def match_event(name: str, line: str | None) -> tuple[int, str] | None:
        """The run's end when an event named @p name stops it: a failure first."""
        for names, end in (
            (args.fail_on_event, (1, "fail")),
            (args.until_event, (0, "event")),
        ):
            if name in names:
                res.matched, res.matched_line = name, line
                return end
        return None

    def connect():
        return socket.create_connection(("127.0.0.1", target.rtt_port), timeout=1.0)

    save = None
    rtt = None
    try:
        save = open(args.save_stream, "wb") if args.save_stream else None  # noqa: SIM115 - closed below
        # An image that writes the event stream is read through its decoder, as JSON events.
        rtt = deluge_events.open_link(
            connect(), args.elf, DEFAULT_NM, save=save, json=True
        )
        decoding = isinstance(rtt, deluge_events.DecodingLink)
        if save and not isinstance(rtt, deluge_events.DecodingLink):
            res.probe_log.append(
                "deluge_jlink: --save-stream: the image writes text, not an event stream"
            )
        if not decoding and (
            args.until_event or args.fail_on_event or args.save_events
        ):
            res.probe_log.append(
                "deluge_jlink: the image writes text, not an event stream: --until-event, --fail-on-event and "
                "--save-events see no events"
            )
        # A character split across two reads is decoded whole.
        utf8 = codecs.getincrementaldecoder("utf-8")("replace")
        buf = ""
        # Level lines go one at a time once the stream runs (its first line), so down 0 never overfills.
        pending_levels = list(args.level)
        by_hash = {deluge_events.channel_hash(n): n for n, _ in args.level}
        res.levels = {n: None for n, _ in args.level}
        stream_running = False
        level_sent_at = 0.0

        def take(chunk: bytes) -> tuple[int, str] | None:
            """Applies @p chunk's whole lines (events, rtt lines, level answers, patterns); returns the outcome a line
            decided, if any."""
            nonlocal buf, stream_running
            outcome = None
            buf += utf8.decode(chunk)
            while "\n" in buf:
                line, buf = buf.split("\n", 1)
                line = line.rstrip("\r")
                if not line:
                    continue
                stream_running = True
                name = None
                if decoding:
                    try:
                        event = json.loads(line)
                    except ValueError:
                        event = None
                    if not isinstance(event, dict):
                        # The decoder writes one object per line; anything else is kept as a text event.
                        event = {"kind": "text", "text": line, "display": line}
                    res.events.append(event)
                    name = deluge_events.event_name(event)
                    line = event.get("display")
                    answer = deluge_events.level_answer(event)
                    if answer and answer[0] in by_hash:
                        res.levels[by_hash[answer[0]]] = answer[1]
                    if name == "EVENTS-DRAIN" and event.get("fields", {}).get("on"):
                        res.probe_log.append(DRAIN_WARNING)
                elif RTT_NOISE.match(line):
                    res.probe_log.append(line)
                    continue
                else:
                    # A text image's lines are text events, as the decoder gives the stream's text.
                    res.events.append({"kind": "text", "text": line, "display": line})
                if line is not None:
                    res.rtt.append(line)
                    if not args.quiet:
                        print(line, file=sys.stderr, flush=True)
                if name:
                    outcome = match_event(name, line)
                    if outcome:
                        break
                if line is None:
                    # A heartbeat, drop or resync: no text for the patterns.
                    continue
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
            return outcome

        while time.time() < deadline and len(res.rtt) < args.max_lines:
            if (
                pending_levels
                and stream_running
                and time.time() - level_sent_at >= LEVEL_SPACING_S
            ):
                name_, level_ = pending_levels.pop(0)
                rtt.sendall(deluge_events.level_line(name_, level_))
                level_sent_at = time.time()
            try:
                chunk = rtt.recv(4096)
            except TimeoutError:
                continue
            if not chunk:
                # The server drops the connection until the control block is discoverable. Reconnect
                # instead of treating it as end-of-stream, or a slow boot looks like a dead target. A
                # decoding link keeps its decoder, and with it the stream's state, across the reconnect.
                if not decoding:
                    rtt.close()
                time.sleep(0.5)
                if time.time() >= deadline:
                    break
                try:
                    sock = connect()
                except OSError:
                    break
                if decoding:
                    rtt.reattach(sock)
                else:
                    rtt = sock
                continue
            outcome = take(chunk)
            if outcome:
                break
        if outcome is None and decoding:
            # The capture stops for good: what the decoder still had to say is the capture's too.
            outcome = take(rtt.finish())
    except (OSError, subprocess.SubprocessError) as exc:
        outcome = (3, "probe-error")
        res.error = str(exc)
    finally:
        if rtt is not None:
            rtt.close()
        if save:
            save.close()
        if args.save_events:
            deluge_events.write_events(args.save_events, res.events)
        target.close()

    if outcome:
        return finish(outcome[0], outcome[1], res.error)
    if args.until or args.until_event:
        return finish(2, "timeout")
    return finish(0, "completed")


if __name__ == "__main__":
    sys.exit(main())
