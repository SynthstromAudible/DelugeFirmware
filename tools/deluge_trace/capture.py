#!/usr/bin/env python3
"""Capture PTM program-flow trace from the Deluge through a J-Trace PRO's trace port.

Runs on the machine the J-Trace is plugged into (its trace data needs the probe's local USB):

  1. open the probe; select the JLinkScript (a halt-only reset), R7S721020, SWD; connect;
  2. load the ELF through the app-loader's menu (tools/probe_load.py): check the trace pins and the flash, ask
     the next boot to hold, reset through the watchdog, wait for the loader's answer, write the segments
     through the uncached mirror and request the launch, then watch the loader's answer. A refusal, a loader
     that never holds and a request it never takes each end the capture with the reason;
  3. start RTT and wait for the app's first line: the loader has then handed off and no longer reads the SPI
     flash. Only then deselect the flash (its SSL, held after the loader's last read, would keep it driving a
     trace line) and set ICEREGJTTRCSEL.TRCMUX_SEL so P4_2..P4_7 carry the trace port. The pins hold the SPI
     flash's, so nothing may reset the board while they are set: the capture clears them before it ends, and a
     power cycle is needed if that fails (a watchdog reset does not clear them);
  4. find the PTM, funnel, ETF and TPIU from the ROM tables and program them: TPIU 4 bits, continuous
     formatting; ETF as a hardware FIFO; the PTM cycle-accurate, tracing only the given address ranges;
  5. RAWTRACE START, run until the RTT text matches --until (by default the bench's `BENCH-PARKED`, after
     which the device is dark) or the timeout, halt, stop the PTM and flush, RAWTRACE STOP, read every
     byte the probe holds;
  6. clear TRCMUX_SEL and check the flash reads again, resume the core, so a bench image stays parked dark,
     and close.

The trace starts at the first RTT bytes, not at the entry, because they are the proof that the loader has
handed off and no longer reads the SPI flash, which the trace pins take; the app has run since the hand-off. A
run that ends before the trace started (its --until or --fail-on matched the first bytes, or none came) is not a
capture: it exits 3 as `no-trace`.

The RTT bytes are the event stream's frames, undecoded: --until and --fail-on search the text a Rust log record or a
panic carries in its frame, in a whole line or in the unfinished one. A C++ site's frame carries only its arguments,
so no pattern can match a site.

QSPI flash is never written: the image goes to RAM only.

Output, in --out: trace.bin (the raw port bytes), rtt.txt (the target's RTT text, undecoded), meta.json (the
probe, the components found, the PTM register values used, the ranges and every DLL return code), and
jlink.log (the DLL's own log).

--survey only connects, halts, walks the ROM tables, reads the PTM's ID registers and resumes: no load,
no trace.

Exit codes: 0 captured (or surveyed), 1 a --fail-on line matched, 2 timed out before --until, 3 probe
or target error or no trace started, 4 usage error.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import coresight
import jlink
import probe_load
from elf import Elf

# SEGGER_RTT_CB with one up and one down buffer, the "SEGGER RTT" signature first.
RTT_CONTROL_BLOCK_BYTES = 0x30
# The RTT bytes are the event stream's frames, read here undecoded. A Rust log record and a panic carry their text in
# their frame, so these defaults search for it anywhere in a line; a C++ site carries only its arguments, so no pattern
# finds one (BENCH-ERROR among them).
DEFAULT_UNTIL = r"BENCH-PARKED"
DEFAULT_FAIL = (r"panicked at",)


class MemBus:
    """The probe's memory access as a coresight.Bus, logging every write."""

    def __init__(self, link: jlink.JLink) -> None:
        self.link = link
        self.writes: list[tuple[int, int]] = []

    def read_u32(self, addr: int) -> int:
        return self.link.read_u32(addr)

    def write_u32(self, addr: int, value: int) -> None:
        self.writes.append((addr, value))
        self.link.write_u32(addr, value)


def parse_range(text: str) -> tuple[int, int]:
    """START-END or START+SIZE, numbers in any Python base."""
    if "+" in text:
        a, b = text.split("+", 1)
        return int(a, 0), int(a, 0) + int(b, 0)
    a, b = text.split("-", 1)
    return int(a, 0), int(b, 0)


def diagnose_never_held(link: jlink.JLink) -> str:
    """Say why the loader never held: the core, the trace-pin and flash words and the mailbox, each `not read` when
    its read fails."""

    def read(what):
        try:
            return what()
        except jlink.JLinkError:
            return None

    read(link.halt)
    vectors = [
        read(lambda i=i: link.read_u32(probe_load.XIP_BASE + 4 * i))
        for i in range(probe_load.VECTOR_WORDS)
    ]
    return probe_load.diagnose_hold_timeout(
        read(lambda: link.read_reg("R15")),
        read(lambda: link.read_reg("CPSR")),
        read(lambda: link.read_u32(coresight.ICEREG_JTTRCSEL)),
        None if None in vectors else vectors,
        read(lambda: link.read_u32(probe_load.MAILBOX + probe_load.MIRROR)),
    )


def preflight(link: jlink.JLink) -> None:
    """Refuse to reset while the trace pins hold the SPI flash: a set TRCMUX_SEL is cleared and both words read
    again. A read that fails raises; it is never taken for 0."""
    bus = MemBus(link)

    def look(cleared: bool) -> probe_load.Preflight:
        return probe_load.preflight(
            link.read_u32(coresight.ICEREG_JTTRCSEL),
            link.read_u32(probe_load.XIP_BASE),
            cleared=cleared,
        )

    verdict = look(False)
    if verdict.action is probe_load.Action.CLEAR:
        coresight.disable_trace_pins(bus)
        verdict = look(True)
    if verdict.action is probe_load.Action.REFUSE:
        raise jlink.JLinkError(verdict.message)


def watch_launch(link: jlink.JLink, sleep) -> None:
    """Run the core and watch the state word by probe_load.launch_watch_done; raise with the reason unless the
    loader took the request. The core is halted on return."""
    box = probe_load.MAILBOX + probe_load.MIRROR
    states: list[int] = []
    while not probe_load.launch_watch_done(states):
        link.go()
        sleep(probe_load.LAUNCH_POLL_S)
        link.halt()
        states.append(link.read_u32(box))
    outcome = probe_load.launch_outcome(states)
    if outcome is probe_load.LaunchOutcome.REFUSED:
        code = link.read_u32(box + probe_load.REFUSAL_CODE)
        raise jlink.JLinkError(probe_load.refusal_reason(code))
    if outcome is probe_load.LaunchOutcome.NOT_TAKEN:
        raise jlink.JLinkError(probe_load.NOT_TAKEN_MESSAGE)


def load_elf(
    link: jlink.JLink,
    image: Elf,
    log: dict,
    sleep=time.sleep,
    rtt_addr: int | None = None,
) -> None:
    """Load `image` through the app-loader's menu (tools/probe_load.py) and leave the core running the app.

    The trace pins must be clear: this resets the board. An SDRAM RTT control block at `rtt_addr` is erased with
    the load, so the DLL finds only the block the new image sets up. Raises JLinkError with the reason when the
    loader cannot be reached or refuses."""
    p = probe_load.plan(image)
    box = probe_load.MAILBOX + probe_load.MIRROR
    link.halt()
    preflight(link)
    link.write_u8(probe_load.SYSCR3, 0x0F)
    link.write_u32(box, probe_load.HOLD_REQUEST)
    for addr, value in probe_load.WDT_RESET:
        link.write_u16(addr, value)
    link.go()
    t0 = time.monotonic()
    sleep(probe_load.HOLD_WAIT_S)
    link.halt()
    for _ in range(probe_load.HOLD_POLLS):
        if link.read_u32(box) == probe_load.HELD:
            break
        link.go()
        sleep(probe_load.HOLD_POLL_S)
        link.halt()
    else:
        raise jlink.JLinkError(diagnose_never_held(link))
    log["held_after_s"] = round(time.monotonic() - t0, 2)
    t1 = time.monotonic()
    for w in p.writes:
        link.write_mem(w.mirror, w.data)
    if rtt_addr is not None and probe_load.SDRAM[0] <= rtt_addr < probe_load.SDRAM[1]:
        link.write_mem(rtt_addr + probe_load.MIRROR, bytes(RTT_CONTROL_BLOCK_BYTES))
    log["segments"] = [[f"0x{w.addr:08X}", len(w.data)] for w in p.writes]
    link.write_mem(box + 4, p.launch_body())
    link.write_u32(box, probe_load.LAUNCH_REQUEST)
    log["load_seconds"] = round(time.monotonic() - t1, 2)
    watch_launch(link, sleep)
    link.go()


def release_trace_pins(bus: MemBus, err=sys.stderr) -> None:
    """Clear TRCMUX_SEL and judge, as probe_load.preflight does, whether the flash is back: the pins still set, or
    the first flash word all 0xFF, says they still hold it. Either, or an error on the way, prints that the Deluge
    needs a power cycle before the next probe load. Never raises, so it cannot mask the error it runs behind."""
    again = "power-cycle the Deluge before the next probe load"
    try:
        jttrcsel = coresight.disable_trace_pins(bus)
    except Exception as exc:  # noqa: BLE001 - runs in a finally and must not mask the original error
        print(f"capture: could not clear the trace pins ({exc}): {again}", file=err)
        return
    try:
        verdict = probe_load.preflight(
            jttrcsel, bus.read_u32(probe_load.XIP_BASE), cleared=True
        )
    except Exception as exc:  # noqa: BLE001 - runs in a finally and must not mask the original error
        print(
            f"capture: trace pins cleared, but the flash could not be read ({exc}): {again}",
            file=err,
        )
        return
    if verdict.action is probe_load.Action.REFUSE:
        print(f"capture: trace pins still hold the SPI flash: {again}", file=err)


def dump_path(bus: MemBus, path: coresight.TracePath) -> dict[str, str]:
    """The trace path's control registers as they stand."""
    regs = {
        "ETMCR": path.ptm + coresight.ETMCR,
        "ETMSR": path.ptm + coresight.ETMSR,
        "ETMTRACEIDR": path.ptm + coresight.ETMTRACEIDR,
        "ETMTECR1": path.ptm + coresight.ETMTECR1,
        "FUNCTL": path.funnel + coresight.FUNCTL,
        "TPIU_CSPSR": path.tpiu + coresight.TPIU_CSPSR,
        "TPIU_FFCR": path.tpiu + coresight.TPIU_FFCR,
        "TPIU_FFSR": path.tpiu + coresight.TPIU_FFSR,
    }
    if path.etf is not None:
        regs.update(
            ETF_CTL=path.etf + coresight.TMC_CTL,
            ETF_MODE=path.etf + coresight.TMC_MODE,
            ETF_STS=path.etf + coresight.TMC_STS,
            ETF_FFCR=path.etf + coresight.TMC_FFCR,
        )
    return {k: f"0x{bus.read_u32(a):08X}" for k, a in regs.items()}


def survey(link: jlink.JLink, meta: dict) -> None:
    link.halt()
    bus = MemBus(link)
    comps = coresight.walk_rom(bus)
    meta["components"] = [c.describe() for c in comps]
    for line in meta["components"]:
        print(f"capture: {line}", file=sys.stderr)
    path = coresight.TracePath.from_components(comps)
    meta["path"] = {
        k: (None if v is None else f"0x{v:08X}") for k, v in vars(path).items()
    }
    coresight.unlock(bus, path.ptm)
    meta["ptm_id"] = {
        name: f"0x{bus.read_u32(path.ptm + off):08X}"
        for name, off in (
            ("ETMIDR", coresight.ETMIDR),
            ("ETMCCR", coresight.ETMCCR),
            ("ETMCCER", coresight.ETMCCER),
            ("ETMCR", coresight.ETMCR),
            ("ETMSR", coresight.ETMSR),
            ("LSR", coresight.LSR),
        )
    }
    meta["tpiu_sspsr"] = f"0x{bus.read_u32(path.tpiu + coresight.TPIU_SSPSR):08X}"
    meta["jttrcsel"] = f"0x{bus.read_u32(coresight.ICEREG_JTTRCSEL):08X}"
    print(f"capture: PTM {meta['ptm_id']}", file=sys.stderr)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Capture PTM trace through a J-Trace PRO.")
    ap.add_argument("--elf", help="the RAM-linked image to load and run")
    ap.add_argument(
        "--range",
        action="append",
        default=[],
        metavar="START-END",
        help="an address range to trace, [START, END) or START+SIZE (1 to 4)",
    )
    ap.add_argument("--out", default="trace-out", help="the directory to write into")
    ap.add_argument("--until", action="append", default=[], metavar="RE")
    ap.add_argument("--fail-on", action="append", default=[], metavar="RE")
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument(
        "--rtt-address", help="the _SEGGER_RTT address (default: from the ELF)"
    )
    ap.add_argument("--device", default="R7S721020")
    ap.add_argument("--speed", type=int, default=4000, help="SWD clock, kHz")
    ap.add_argument("--script", help="the JLinkScript (rza1_debug.JLinkScript)")
    ap.add_argument("--serial", type=int, help="the probe's USB serial number")
    ap.add_argument(
        "--library", help="the J-Link DLL (default $JLINK_LIBRARY or /opt/SEGGER)"
    )
    ap.add_argument("--trace-id", type=lambda s: int(s, 0), default=0x10)
    ap.add_argument("--timestamps", action="store_true")
    ap.add_argument("--no-cycle-accurate", action="store_true")
    ap.add_argument("--branch-broadcast", action="store_true")
    ap.add_argument(
        "--exec",
        action="append",
        default=[],
        metavar="CMD",
        help="a J-Link command string run before RAWTRACE START, e.g. 'TraceSampleAdjust TD = 1000'",
    )
    ap.add_argument(
        "--funnel-ports",
        type=lambda s: int(s, 0),
        default=0x1,
        help="the trace funnel's enabled slave ports, a bit mask (the PTM's is port 0)",
    )
    ap.add_argument("--survey", action="store_true", help="walk the ROM tables only")
    args = ap.parse_args(argv)

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    meta: dict = {"argv": sys.argv[1:], "dll_calls": {}}
    calls = meta["dll_calls"]

    def finish(code: int, outcome: str, error: str | None = None) -> int:
        meta["outcome"] = outcome
        meta["exit"] = code
        if error:
            meta["error"] = error
            print(f"capture: {outcome}: {error}", file=sys.stderr)
        (out / "meta.json").write_text(json.dumps(meta, indent=2) + "\n")
        return code

    if not args.survey:
        if not args.elf or not args.range:
            return finish(4, "usage", "--elf and at least one --range are needed")
        if len(args.range) > 4:
            return finish(4, "usage", "at most four ranges")
    try:
        ranges = [parse_range(r) for r in args.range]
    except ValueError as e:
        return finish(4, "usage", f"bad --range: {e}")
    meta["ranges"] = [[f"0x{a:08X}", f"0x{b:08X}"] for a, b in ranges]

    image = Elf(args.elf) if args.elf else None
    rtt_addr = None
    if image is not None:
        rtt_addr = (
            int(args.rtt_address, 0)
            if args.rtt_address
            else image.symbol("_SEGGER_RTT")
        )
        if rtt_addr is None:
            return finish(4, "usage", "no _SEGGER_RTT in the ELF; pass --rtt-address")
        meta["rtt_address"] = f"0x{rtt_addr:08X}"

    try:
        link = jlink.JLink(args.library)
    except (OSError, jlink.JLinkError) as e:
        return finish(3, "probe-error", str(e))
    meta["library"] = str(link.path)

    try:
        link.open(args.serial, str((out / "jlink.log").resolve()))
        meta["probe"] = {
            "serial": link.serial(),
            "dll_version": link.dll_version(),
            "firmware": link.firmware(),
        }
        link.connect(args.device, args.speed, args.script)
        if args.survey:
            survey(link, meta)
            link.go()
            return finish(0, "surveyed")
        return run(link, args, image, ranges, rtt_addr, out, meta, calls, finish)
    except (jlink.JLinkError, LookupError, TimeoutError, ValueError) as e:
        return finish(3, "probe-error", str(e))
    finally:
        link.close()


class RttWatch:
    """The target's RTT text, matched against the --until and --fail-on patterns: each line as it completes, and the
    unfinished one after every read, since a frame of the event stream need not end a line."""

    def __init__(self, untils, fails) -> None:
        self.untils, self.fails = untils, fails
        self.lines: list[str] = []
        self.pending = ""
        self.seen = False
        self.outcome: tuple[int, str] | None = None

    def match(self, text: str) -> None:
        if any(p.search(text) for p in self.fails):
            self.outcome = (1, "fail")
        elif any(p.search(text) for p in self.untils):
            self.outcome = (0, "pattern")

    def poll(self, link: jlink.JLink) -> None:
        chunk = link.rtt_read()
        if not chunk:
            time.sleep(0.02)
            return
        self.seen = True
        self.pending += chunk.decode("utf-8", "replace")
        while "\n" in self.pending and self.outcome is None:
            line, self.pending = self.pending.split("\n", 1)
            line = line.rstrip("\r")
            self.lines.append(line)
            self.match(line)
        if self.outcome is None and self.pending:
            self.match(self.pending)


def run(link, args, image, ranges, rtt_addr, out, meta, calls, finish) -> int:
    load_elf(link, image, meta.setdefault("load", {}), rtt_addr=rtt_addr)
    bus = MemBus(link)
    rtt = RttWatch(
        [re.compile(p) for p in (args.until or [DEFAULT_UNTIL])],
        [re.compile(p) for p in (args.fail_on or list(DEFAULT_FAIL))],
    )
    trace = bytearray()
    reads = []
    pins_set = False
    path = None
    try:
        started = time.monotonic()
        link.rtt_start(rtt_addr)
        # The app's first RTT bytes say the loader has handed off, so the SPI flash is no longer read:
        # only now may the trace pins take its pins.
        while (
            not rtt.seen
            and rtt.outcome is None
            and time.monotonic() - started < args.timeout
        ):
            rtt.poll(link)
        if rtt.seen and rtt.outcome is None:
            link.halt()
            # The loader's last flash read can leave the flash selected, driving a pin the trace port is about to
            # take: deselect it first.
            meta["cmnsr"] = f"0x{coresight.release_flash_select(bus):08X}"
            pins_set = True
            meta["jttrcsel"] = f"0x{coresight.enable_trace_pins(bus):08X}"
            comps = coresight.walk_rom(bus)
            meta["components"] = [c.describe() for c in comps]
            path = coresight.TracePath.from_components(comps)
            meta["path"] = {
                k: (None if v is None else f"0x{v:08X}") for k, v in vars(path).items()
            }
            cfg = coresight.PtmConfig(
                ranges=ranges,
                trace_id=args.trace_id,
                cycle_accurate=not args.no_cycle_accurate,
                timestamps=args.timestamps,
                branch_broadcast=args.branch_broadcast,
            )
            meta["ptm"] = {
                k: f"0x{v:08X}"
                for k, v in coresight.program(
                    bus, path, cfg, funnel_ports=args.funnel_ports
                ).items()
            }
            meta["trace_id"] = cfg.trace_id
            print(f"capture: PTM {meta['ptm']}", file=sys.stderr)
            for cmd in args.exec:
                calls[f"exec {cmd}"] = link.exec_command(cmd) or "ok"
            calls["RAWTRACE_GET_CAPS"] = link.rawtrace(jlink.RAWTRACE_GET_CAPS)
            calls["RAWTRACE_GET_TRACE_FREQ"] = link.rawtrace(
                jlink.RAWTRACE_GET_TRACE_FREQ
            )
            calls["RAWTRACE_START"] = link.rawtrace(jlink.RAWTRACE_START)[0]
            meta["after_start"] = dump_path(bus, path)
            link.go()
            while rtt.outcome is None and time.monotonic() - started < args.timeout:
                rtt.poll(link)
        meta["run_seconds"] = round(time.monotonic() - started, 2)
        outcome = rtt.outcome or (2, "timeout")

        link.halt()
        if path is not None:
            coresight.stop(bus, path)
            calls["RAWTRACE_STOP"] = link.rawtrace(jlink.RAWTRACE_STOP)[0]
            while True:
                piece = link.rawtrace_read()
                reads.append(len(piece))
                if not piece:
                    break
                trace += piece
            calls["RAWTRACE_Read"] = reads
        link.rtt_stop()
    finally:
        if pins_set:
            release_trace_pins(bus)
        # Resume, on error paths too: a bench image that reached its parked loop stays there, dark.
        try:
            link.go()
        except Exception as exc:  # noqa: BLE001 - runs in a finally and must not mask the original error
            print(f"capture: could not resume the core: {exc}", file=sys.stderr)

    (out / "trace.bin").write_bytes(bytes(trace))
    text = rtt.lines + ([rtt.pending] if rtt.pending else [])
    (out / "rtt.txt").write_text("\n".join(text) + ("\n" if text else ""))
    meta["trace_bytes"] = len(trace)
    meta["rtt_lines"] = len(rtt.lines)
    meta["trace_started"] = path is not None
    print(
        f"capture: {outcome[1]}, {len(trace)} trace bytes, {len(rtt.lines)} RTT lines",
        file=sys.stderr,
    )
    if path is None and outcome[0] != 1:
        meta["run_outcome"] = outcome[1]
        return finish(
            3,
            "no-trace",
            f"the run ended before the trace started ({outcome[1]}): no capture",
        )
    return finish(*outcome)


if __name__ == "__main__":
    sys.exit(main())
