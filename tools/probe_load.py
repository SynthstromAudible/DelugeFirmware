"""Load an ELF onto the Deluge through the app-loader's menu, never around it.

The steps:
1. The probe writes a hold request into the loader's mailbox (deluge-sdk `deluge_image::probe`, in data-retention
   RAM, which no reset clears).
2. It resets the board through the watchdog.
3. It waits for the loader to answer that it holds in its menu, with SDRAM up and its caches clean.
4. It writes the ELF's segments through the uncached mirror: SDRAM ones where they run, SRAM ones (where the loader
   itself runs) into the loader's staging window.
5. It writes the launch request last.
6. The loader checks the request, moves the staged segments with its trampoline and branches. It empties the state
   word as soon as it has copied the request out; on a refusal it then writes the refusal's code and HELD again. So
   the probe watches the state word for LAUNCH_WAIT_S: HELD again is a refusal, an empty word throughout is a launch.

SDRAM is configured in one place, the loader, and the branch gets the trampoline's cache maintenance.

This module is the plan and the command sequences; tools/deluge_jlink.py, tools/deluge_run.py and
tools/deluge_trace/capture.py drive a probe with them.
"""

from __future__ import annotations

import enum
import re
import struct
import zlib
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

try:
    from deluge_trace.coresight import (
        ICEREG_JTTRCSEL,
        ICEREG_LOCKACCESS,
        LAR_KEY,
        TRCMUX_SEL,
    )
except ModuleNotFoundError as exc:
    # Inside tools/deluge_trace/ (and on the probe's Pi) there is no deluge_trace package: the script
    # deluge_trace.py shadows it, or nothing of that name exists, and the modules are top-level.
    if exc.name not in ("deluge_trace", "deluge_trace.coresight"):
        raise
    from coresight import (
        ICEREG_JTTRCSEL,
        ICEREG_LOCKACCESS,
        LAR_KEY,
        TRCMUX_SEL,
    )

MAILBOX = 0x2000F000
MIRROR = 0x40000000
HOLD_REQUEST = 0x444C4850  # b"PHLD"
HELD = 0x444C484C  # b"LHLD"
LAUNCH_REQUEST = 0x48434C50  # b"PLCH"
# The mailbox word that, while the state word reads HELD, holds the last refusal's code (deluge_image::probe).
REFUSAL_CODE = 0x08
SDRAM = (0x0C000000, 0x0FD20000)
SRAM = (0x20020000, 0x20300000)
RETENTION = (0x20000000, 0x20020000)
STAGE_BASE = 0x0FD20000
MAX_DESCS = 16
# CPG.SYSCR3: write-enable the data-retention RAM banks, whatever the running firmware left.
SYSCR3 = 0xFCFE0408
# WDT reset, 16-bit writes (rza1-hal wdt.rs): clear WOVF; stop; zero the count; reset on overflow; start, fastest clock.
WDT_RESET = (
    (0xFCFE0004, 0xA500),
    (0xFCFE0000, 0xA558),
    (0xFCFE0002, 0x5A00),
    (0xFCFE0004, 0x5A40),
    (0xFCFE0000, 0xA578),
)
# The SPI flash, memory-mapped: the loader runs from it, and it reads all-0xFF while the trace port owns its pins.
XIP_BASE = 0x18000000
# The loader's refusal codes (the display's `CODE nn`); after one the mailbox returns to HELD with the code at
# REFUSAL_CODE. 35 comes only from the host-side parser: the loader reads a fixed-size mailbox and never gives it.
REFUSAL_CODES = {
    31: "the request's CRC does not match",
    32: "no descriptors, or more than the loader takes",
    33: "a descriptor is not where the loader would put its segment",
    34: "the entry is misaligned or outside every segment",
    35: "the request is shorter than its count says (host-side parser only)",
    36: "a descriptor the hand-off could not route",
}
# How long the loader takes from the reset to its menu, then how often and how many times to look for its answer.
HOLD_WAIT_S = 3.0
HOLD_POLL_S = 0.25
HOLD_POLLS = 40
# How long to watch the state word after the launch request. The loader polls every 20 ms and answers a refusal
# within a few more, so a word still empty after this is a launch.
LAUNCH_POLL_S = 0.1
LAUNCH_POLLS = 20
LAUNCH_WAIT_S = LAUNCH_POLL_S * LAUNCH_POLLS
# The J-Link watch ends early once the word has read empty on polls this far apart (LAUNCH_EMPTY_POLLS of them, one
# LAUNCH_POLL_S of running apart): a refusal's HELD would have come back by then, and each poll halts the launched
# image.
LAUNCH_SETTLE_S = 0.2
LAUNCH_EMPTY_POLLS = round(LAUNCH_SETTLE_S / LAUNCH_POLL_S) + 1


def launch_watch_done(states: Sequence[int]) -> bool:
    """Whether the launch watch, having read `states` (one state word per poll), can stop: the word reads HELD
    (refused), has read empty on LAUNCH_EMPTY_POLLS polls running (taken), or LAUNCH_POLLS polls are used up. A word
    that stays PLCH runs the whole window. The gdb watch in `launch_check_jlink` is this rule in gdb's script."""
    if not states:
        return False
    if states[-1] == HELD or len(states) >= LAUNCH_POLLS:
        return True
    tail = states[-LAUNCH_EMPTY_POLLS:]
    return len(tail) == LAUNCH_EMPTY_POLLS and not any(tail)


class PlanError(ValueError):
    """The ELF can't be loaded through the loader."""


@dataclass(frozen=True)
class Write:
    """Bytes to write at a physical address; the probe writes them at `mirror`."""

    addr: int
    data: bytes

    @property
    def mirror(self) -> int:
        return self.addr + MIRROR


@dataclass(frozen=True)
class Desc:
    """deluge_image::elf::SegDesc."""

    src: int
    dst: int
    filesz: int
    zero_extra: int = 0


@dataclass(frozen=True)
class Paint:
    """Fill `length` bytes at `addr` with `word` before the image runs (device_check's stack paint)."""

    addr: int
    length: int
    word: int


@dataclass(frozen=True)
class Plan:
    entry: int
    writes: tuple[Write, ...]
    descs: tuple[Desc, ...]

    def launch_body(self) -> bytes:
        """The mailbox from its CRC on: what the probe writes before the state word."""
        body = struct.pack("<II", self.entry, len(self.descs))
        body += b"".join(
            struct.pack("<IIII", d.src, d.dst, d.filesz, d.zero_extra)
            for d in self.descs
        )
        return struct.pack("<I", zlib.crc32(body)) + body

    def launch_request(self) -> bytes:
        return struct.pack("<I", LAUNCH_REQUEST) + self.launch_body()


def parse_paint(text: str) -> Paint:
    addr, length, word = (int(x, 0) for x in text.split(":"))
    if length <= 0 or length % 4:
        raise PlanError(f"a paint's length is a positive multiple of 4, not {length}")
    return Paint(addr, length, word)


def _place(addr: int, data: bytes) -> tuple[Write, Desc] | None:
    end = addr + len(data)
    if not data:
        raise PlanError(f"{addr:#010x}: an empty segment")
    if RETENTION[0] <= addr < RETENTION[1]:
        return None
    if SDRAM[0] <= addr and end <= SDRAM[1]:
        return Write(addr, data), Desc(addr, addr, len(data))
    if SRAM[0] <= addr and end <= SRAM[1]:
        stage = STAGE_BASE + addr - SRAM[0]
        return Write(stage, data), Desc(stage, addr, len(data))
    raise PlanError(f"{addr:#010x}+{len(data):#x} is neither SDRAM nor SRAM app space")


def plan(elf, paints: Sequence[Paint] = ()) -> Plan:
    """`elf`'s file-backed PT_LOADs (a deluge_trace.elf.Elf), then `paints`, as writes and descriptors.

    Checked as the loader checks a launch request (deluge_image::probe): no empty segment, no two overlapping, an
    entry 4-aligned with its whole word inside a segment. A mirror-addressed paddr is refused, being neither SDRAM nor
    SRAM app space; no linker script emits one. Retention-RAM segments are skipped."""
    placed = [_place(s.paddr, s.data) for s in elf.segments()]
    placed += [
        _place(p.addr, struct.pack("<I", p.word) * (p.length // 4)) for p in paints
    ]
    kept = [x for x in placed if x is not None]
    if not kept or len(kept) > MAX_DESCS:
        raise PlanError(f"{len(kept)} segments; the loader takes 1 to {MAX_DESCS}")
    descs = tuple(d for _, d in kept)
    for i, d in enumerate(descs):
        for e in descs[:i]:
            if d.dst < e.dst + e.filesz and e.dst < d.dst + d.filesz:
                raise PlanError(f"segments at {e.dst:#010x} and {d.dst:#010x} overlap")
    entry = elf.entry
    if entry % 4 or not any(
        d.dst <= entry and entry + 4 <= d.dst + d.filesz for d in descs
    ):
        raise PlanError(f"entry {entry:#010x} is misaligned or outside every segment")
    return Plan(entry, tuple(w for w, _ in kept), descs)


def _word(addr: int) -> str:
    return f"*(unsigned int *){addr:#x}"


def jlink_commands(p: Plan, files: Path) -> list[str]:
    """gdb commands (for a `-x` script, through the J-Link GDB server) that load `p` through the loader. Writes the
    segment and mailbox files into `files`.

    One session from the trace-pin preflight to the launch check: a second gdb connection right after the first
    breaks the handshake through a remote J-Link. Every refusal prints its reads, detaches (which resumes the core)
    and quits non-zero; `jlink_failure` reads the transcript. A launch ends with the core halted and gdb's register
    cache flushed, ready for the caller's `continue`.

    A gdb error (a failed read or write, a lost server) aborts the script where it stands: no `detach` runs, gdb
    quits from there, which may kill the session and leave the core halted. `jlink_failure` says so for every
    transcript that stops short of a scripted end."""
    box = MAILBOX + MIRROR
    cmds = preflight_jlink()
    cmds += [
        f"monitor memU8 {SYSCR3:#x} = 0x0f",
        f"set {_word(box)} = {HOLD_REQUEST:#x}",
    ]
    cmds += [f"monitor memU16 {a:#x} = {v:#x}" for a, v in WDT_RESET]
    cmds += [
        "monitor go",
        f"monitor sleep {int(HOLD_WAIT_S * 1000)}",
        "monitor halt",
        "set $deluge_polls = 0",
        f"while {_word(box)} != {HELD:#x} && $deluge_polls < {HOLD_POLLS}",
        "  monitor go",
        f"  monitor sleep {int(HOLD_POLL_S * 1000)}",
        "  monitor halt",
        "  set $deluge_polls = $deluge_polls + 1",
        "end",
        f"if {_word(box)} != {HELD:#x}",
        f"  echo {NEVER_HELD_MARKER}\\n",
        *(f"  {c}" for c in diagnose_reads_jlink()[1:]),
        "  detach",
        "  quit 2",
        "end",
    ]
    for i, w in enumerate(p.writes):
        path = files / f"seg{i}.bin"
        path.write_bytes(w.data)
        cmds.append(f"restore {path} binary {w.mirror:#x}")
    body = files / "mailbox.bin"
    body.write_bytes(p.launch_body())
    cmds += [
        f"restore {body} binary {box + 4:#x}",
        f"set {_word(box)} = {LAUNCH_REQUEST:#x}",
        f"echo {LAUNCH_REQUESTED_MARKER}\\n",
    ]
    return cmds + launch_check_jlink()


def launch_check_jlink() -> list[str]:
    """gdb commands that run the core for up to LAUNCH_WAIT_S after the launch request and watch the state word: HELD
    again prints the refusal's code (`deluge-probe-load: refused = <code>`), a word that stays non-empty says the loader
    never took the request, and an empty one prints LAUNCHING_MARKER with the core halted.

    The watch ends at HELD, or once the word has read empty for LAUNCH_SETTLE_S (LAUNCH_EMPTY_POLLS polls), so the
    launched image is halted a few times rather than for the whole window. Reading the word through the AHB-AP with
    the core running would halt it not at all; whether the J-Link server does that is for the rig to evaluate."""
    box = MAILBOX + MIRROR
    return [
        "set $deluge_polls = 0",
        "set $deluge_empty = 0",
        (
            f"while {_word(box)} != {HELD:#x} && $deluge_polls < {LAUNCH_POLLS}"
            f" && $deluge_empty < {LAUNCH_EMPTY_POLLS}"
        ),
        "  monitor go",
        f"  monitor sleep {int(LAUNCH_POLL_S * 1000)}",
        "  monitor halt",
        "  set $deluge_polls = $deluge_polls + 1",
        f"  if {_word(box)} == 0",
        "    set $deluge_empty = $deluge_empty + 1",
        "  else",
        "    set $deluge_empty = 0",
        "  end",
        "end",
        "maintenance flush register-cache",
        f"if {_word(box)} == {HELD:#x}",
        f'  printf "deluge-probe-load: refused = %u\\n", {_word(box + REFUSAL_CODE)}',
        "  detach",
        "  quit 3",
        "end",
        f"if {_word(box)} != 0",
        f"  echo {NOT_TAKEN_MARKER}\\n",
        f"  {_read_jlink(box)}",
        "  detach",
        "  quit 3",
        "end",
        f"echo {LAUNCHING_MARKER}\\n",
    ]


def probe_rs_steps(
    p: Plan, files: Path, base: Sequence[str]
) -> tuple[list[list[str]], list[list[str]]]:
    """probe-rs commands: those that request the hold and reset, and those that write the image and request the
    launch once the loader holds. `base` is `["probe-rs", "--chip", CHIP, ...]`: its first word is the program, the rest
    go after each sub-command."""
    box = MAILBOX + MIRROR

    before = [
        _write_probe_rs(base, "b8", SYSCR3, 0x0F),
        _write_probe_rs(base, "b32", box, HOLD_REQUEST),
    ]
    before += [_write_probe_rs(base, "b16", a, v) for a, v in WDT_RESET]
    after: list[list[str]] = []
    for i, w in enumerate(p.writes):
        path = files / f"seg{i}.bin"
        path.write_bytes(w.data)
        after.append(_download_probe_rs(base, w.mirror, path))
    body = files / "mailbox.bin"
    body.write_bytes(p.launch_body())
    after.append(_download_probe_rs(base, box + 4, body))
    after.append(_write_probe_rs(base, "b32", box, LAUNCH_REQUEST))
    return before, after


NEVER_HELD_MARKER = "deluge-probe-load: the loader never held"
LAUNCH_REQUESTED_MARKER = "deluge-probe-load: launch requested"
NOT_TAKEN_MARKER = "deluge-probe-load: the loader never took the launch request"
LAUNCHING_MARKER = "deluge-probe-load: launching"
PINS_CLEARED_MARKER = "deluge-probe-load: trace pins cleared"
PREFLIGHT_REFUSED_MARKER = "deluge-probe-load: preflight refused"
NOT_TAKEN_MESSAGE = (
    f"the loader never took the launch request within {LAUNCH_WAIT_S:g} s:"
    " the core is halted or the loader is not polling"
)

TRACE_PINS_MESSAGE = "trace pins hold the SPI flash (ICEREG JTTRCSEL.TRCMUX_SEL): power-cycle the Deluge, then load again"
BLANK_FLASH_MESSAGE = "the SPI flash reads all 0xFF with the trace pins released: it is blank or unreadable"
_FF = 0xFFFFFFFF


class Action(enum.Enum):
    GO = "go"
    CLEAR = "clear"
    REFUSE = "refuse"


@dataclass(frozen=True)
class Preflight:
    """What to do before the hold-and-reset; `message` says why when `action` is REFUSE."""

    action: Action
    message: str = ""


def preflight(jttrcsel: int, vector0: int, cleared: bool = False) -> Preflight:
    """Decide from ICEREG JTTRCSEL and the word at XIP_BASE whether the loader can boot after a reset.

    TRCMUX_SEL survives the watchdog reset and, while set, the flash reads all 0xFF and the core boots into the
    undefined-instruction vector. A set bit is CLEARed; the driver then re-reads both words and calls again with
    `cleared=True`. A flash that still reads 0xFF after a clear is held by the pins past what a write undoes."""
    if jttrcsel & TRCMUX_SEL:
        return (
            Preflight(Action.REFUSE, TRACE_PINS_MESSAGE)
            if cleared
            else Preflight(Action.CLEAR)
        )
    if vector0 == _FF:
        return Preflight(
            Action.REFUSE, TRACE_PINS_MESSAGE if cleared else BLANK_FLASH_MESSAGE
        )
    return Preflight(Action.GO)


class LaunchOutcome(enum.Enum):
    LAUNCHING = "launching"
    REFUSED = "refused"
    NOT_TAKEN = "not taken"


def launch_outcome(states: Sequence[int]) -> LaunchOutcome:
    """What the state words read after the launch request say. The loader empties the word on taking a request and
    writes HELD again a moment later on a refusal, so one empty read is not a launch: only the last one counts."""
    if HELD in states:
        return LaunchOutcome.REFUSED
    if states and states[-1] == 0:
        return LaunchOutcome.LAUNCHING
    return LaunchOutcome.NOT_TAKEN


def refusal_reason(code: int) -> str:
    """The message for a launch request the loader refused with `code`."""
    why = REFUSAL_CODES.get(code, "not a code the loader gives")
    return f"the loader refused the launch request: CODE {code}, {why}"


class ReadError(ValueError):
    """A word the verdict needs is not in the transcript: its read failed."""


_PROBE_LINE = re.compile(
    r"^deluge-probe-load: (\w+) = (0x[0-9a-fA-F]+|\d+)\s*$", re.MULTILINE
)


def parse_reads(lines: Sequence[str]) -> dict[str, int]:
    """The `deluge-probe-load: <name> = <value>` lines gdb printed: names are `pc`, `cpsr`, `refused` or an address
    as printf's `%#x` writes it. The last value of a name wins."""
    return {m[1]: int(m[2], 0) for m in _PROBE_LINE.finditer("\n".join(lines))}


def _get(reads: dict[str, int], addr: int) -> int | None:
    return reads.get(f"{addr:#x}")


def _after(lines: Sequence[str], marker: str) -> list[str]:
    """The lines after the last `marker`."""
    at = max(i for i, ln in enumerate(lines) if marker in ln)
    return list(lines[at + 1 :])


def preflight_from_reads(lines: Sequence[str]) -> Preflight:
    """The preflight's verdict from the reads `preflight_jlink` printed; ReadError when one is missing."""
    if any(PREFLIGHT_REFUSED_MARKER in ln for ln in lines):
        lines = lines[
            : max(i for i, ln in enumerate(lines) if PREFLIGHT_REFUSED_MARKER in ln)
        ]
    reads = parse_reads(lines)
    jttrcsel, vector0 = _get(reads, ICEREG_JTTRCSEL), _get(reads, XIP_BASE)
    if jttrcsel is None or vector0 is None:
        raise ReadError("the trace-pin and flash reads are missing")
    return preflight(
        jttrcsel, vector0, cleared=any(PINS_CLEARED_MARKER in ln for ln in lines)
    )


def diagnose_hold_timeout_from_reads(lines: Sequence[str]) -> str:
    """diagnose_hold_timeout from the reads gdb printed after NEVER_HELD_MARKER; a read that failed is `not read`."""
    reads = parse_reads(_after(lines, NEVER_HELD_MARKER))
    words = [_get(reads, XIP_BASE + 4 * i) for i in range(VECTOR_WORDS)]
    return diagnose_hold_timeout(
        reads.get("pc"),
        reads.get("cpsr"),
        _get(reads, ICEREG_JTTRCSEL),
        None if None in words else words,
        _get(reads, MAILBOX + MIRROR),
    )


def _tail(lines: Sequence[str], n: int = 3) -> str:
    return " | ".join(ln.strip() for ln in lines[-n:] if ln.strip()) or "no output"


ABORTED_NOTE = "gdb stopped before the script detached, so the core may be left halted (load again, or power-cycle the Deluge)"


def jlink_failure(lines: Sequence[str]) -> str:
    """Why a `jlink_commands` session ended without LAUNCHING_MARKER, from its transcript. A transcript that stops
    short of one of the script's own ends was aborted by a gdb error or a kill, and carries ABORTED_NOTE."""
    if any(PREFLIGHT_REFUSED_MARKER in ln for ln in lines):
        try:
            return preflight_from_reads(lines).message or _tail(lines)
        except ReadError:
            return f"preflight reads failed: {_tail(lines)}; {ABORTED_NOTE}"
    try:
        preflight_from_reads(lines)
    except ReadError:
        return f"preflight reads failed: {_tail(lines)}; {ABORTED_NOTE}"
    if any(NEVER_HELD_MARKER in ln for ln in lines):
        text = diagnose_hold_timeout_from_reads(lines)
        return f"{text} ({ABORTED_NOTE})" if "not read" in text else text
    if any(LAUNCH_REQUESTED_MARKER in ln for ln in lines):
        reads = parse_reads(_after(lines, LAUNCH_REQUESTED_MARKER))
        if "refused" in reads:
            return refusal_reason(reads["refused"])
        if any(NOT_TAKEN_MARKER in ln for ln in lines):
            return NOT_TAKEN_MESSAGE
        return f"the launch check did not finish: {_tail(lines)}; {ABORTED_NOTE}"
    return f"the launch was never requested (the load did not finish): {_tail(lines)}; {ABORTED_NOTE}"


def _read_jlink(addr: int) -> str:
    return f'printf "deluge-probe-load: %#x = %#x\\n", {addr:#x}, {_word(addr)}'


def preflight_reads_jlink() -> list[str]:
    """gdb commands that print `deluge-probe-load: <addr> = <value>` for JTTRCSEL, then the flash's first word."""
    return [_read_jlink(ICEREG_JTTRCSEL), _read_jlink(XIP_BASE)]


def preflight_jlink() -> list[str]:
    """gdb commands that halt the core and apply `preflight` before the hold-and-reset: a set TRCMUX_SEL is cleared
    and both words read again; pins still set or a flash still all 0xFF end the session (detached, `quit 3`).
    `preflight_from_reads` gives the verdict's words from the transcript."""
    mux_set = f"({_word(ICEREG_JTTRCSEL)} & {TRCMUX_SEL:#x}) != 0"
    return [
        "monitor halt",
        *preflight_reads_jlink(),
        f"if {mux_set}",
        *(f"  {c}" for c in clear_trcmux_jlink()),
        f"  echo {PINS_CLEARED_MARKER}\\n",
        *(f"  {c}" for c in preflight_reads_jlink()),
        "end",
        f"if {mux_set} || {_word(XIP_BASE)} == {_FF:#x}",
        f"  echo {PREFLIGHT_REFUSED_MARKER}\\n",
        "  detach",
        "  quit 3",
        "end",
    ]


def clear_trcmux_jlink() -> list[str]:
    """gdb commands that clear TRCMUX_SEL: the ICEREG lock key, then a read-modify-write."""
    return [
        f"set {_word(ICEREG_LOCKACCESS)} = {LAR_KEY:#x}",
        f"set {_word(ICEREG_JTTRCSEL)} = {_word(ICEREG_JTTRCSEL)} & ~{TRCMUX_SEL:#x}",
    ]


def _write_probe_rs(
    base: Sequence[str], width: str, addr: int, value: int
) -> list[str]:
    return [base[0], "write", *base[1:], width, f"{addr:#x}", f"{value:#x}"]


def _download_probe_rs(base: Sequence[str], addr: int, path: Path) -> list[str]:
    return [
        base[0],
        "download",
        *base[1:],
        "--binary-format",
        "bin",
        "--base-address",
        f"{addr:#x}",
        str(path),
    ]


def poll_mailbox_probe_rs(base: Sequence[str]) -> list[str]:
    """The probe-rs read of the mailbox's state word: polled for HELD after the reset, and for the answer after the
    launch request."""
    return read_probe_rs(base, MAILBOX + MIRROR)


def read_refusal_probe_rs(base: Sequence[str]) -> list[str]:
    """The probe-rs read of the refusal code, valid while the state word reads HELD."""
    return read_probe_rs(base, MAILBOX + MIRROR + REFUSAL_CODE)


def read_probe_rs(base: Sequence[str], addr: int) -> list[str]:
    """The probe-rs read of the word at `addr`."""
    return [base[0], "read", *base[1:], "b32", f"{addr:#x}", "1"]


def preflight_reads_probe_rs(base: Sequence[str]) -> list[list[str]]:
    """probe-rs reads of JTTRCSEL, then the flash's first word."""
    return [read_probe_rs(base, ICEREG_JTTRCSEL), read_probe_rs(base, XIP_BASE)]


def clear_trcmux_probe_rs(base: Sequence[str], jttrcsel: int) -> list[list[str]]:
    """probe-rs writes that clear TRCMUX_SEL in `jttrcsel` (the value just read): the lock key, then the register."""
    return [
        _write_probe_rs(base, "b32", ICEREG_LOCKACCESS, LAR_KEY),
        _write_probe_rs(base, "b32", ICEREG_JTTRCSEL, jttrcsel & ~TRCMUX_SEL),
    ]


_MODES = {
    0x10: "USR",
    0x11: "FIQ",
    0x12: "IRQ",
    0x13: "SVC",
    0x17: "ABT",
    0x1B: "UND",
    0x1F: "SYS",
}
_MAILBOX_NAMES = {
    HOLD_REQUEST: "PHLD, the hold request the loader never took",
    HELD: "LHLD, the loader holding",
    LAUNCH_REQUEST: "PLCH, a launch request not yet consumed",
    0: "empty",
}
VECTOR_WORDS = 4


def cpu_mode(cpsr: int) -> str:
    """The ARM mode named by CPSR[4:0]."""
    bits = cpsr & 0x1F
    return _MODES.get(bits, f"mode {bits:#x}")


def diagnose_reads_jlink() -> list[str]:
    """gdb commands that halt the core and print what `diagnose_hold_timeout` takes, each as `deluge-probe-load:
    <name> = <value>`: pc, cpsr, JTTRCSEL, the first flash words and the mailbox word. The first is the halt, which
    a caller that has just halted drops."""
    cmds = [
        "monitor halt",
        # A `monitor halt` (or go) runs behind gdb's back: without the flush $pc and $cpsr are those gdb cached.
        "maintenance flush register-cache",
        'printf "deluge-probe-load: pc = %#x\\n", $pc',
        'printf "deluge-probe-load: cpsr = %#x\\n", $cpsr',
        _read_jlink(ICEREG_JTTRCSEL),
    ]
    cmds += [_read_jlink(XIP_BASE + 4 * i) for i in range(VECTOR_WORDS)]
    return cmds + [_read_jlink(MAILBOX + MIRROR)]


def diagnose_reads_probe_rs(base: Sequence[str]) -> list[list[str]]:
    """probe-rs memory reads for the same diagnosis: JTTRCSEL, the first flash words, the mailbox word. The core's pc
    and cpsr come from the driver's own halt."""
    return [
        read_probe_rs(base, ICEREG_JTTRCSEL),
        [base[0], "read", *base[1:], "b32", f"{XIP_BASE:#x}", str(VECTOR_WORDS)],
        read_probe_rs(base, MAILBOX + MIRROR),
    ]


def diagnose_hold_timeout(
    pc: int | None,
    cpsr: int | None,
    jttrcsel: int | None,
    vector_words: Sequence[int] | None,
    mailbox_word: int | None,
) -> str:
    """Say what the core was doing when the loader never answered HELD, and the likely cause. A None is a read that
    failed or that the probe cannot make (probe-rs reads no registers): it is said as `not read`, never guessed."""
    mux = jttrcsel is not None and bool(jttrcsel & TRCMUX_SEL)
    flash_ff = bool(vector_words) and all(w == _FF for w in vector_words)
    mode = cpu_mode(cpsr) if cpsr is not None else None
    core = (
        f"core at {pc:#010x} in {mode} mode"
        if pc is not None and mode is not None
        else "core state not read"
    )
    flash = (
        "not read"
        if not vector_words
        else "reads all 0xFF"
        if flash_ff
        else "is not all 0xFF"
    )
    trcmux = "not read" if jttrcsel is None else "set" if mux else "clear"
    mailbox = (
        "not read"
        if mailbox_word is None
        else _MAILBOX_NAMES.get(mailbox_word, f"{mailbox_word:#010x}")
    )
    facts = (
        f"the loader did not hold within {HOLD_WAIT_S + HOLD_POLLS * HOLD_POLL_S:g} s: "
        f"{core}; flash at {XIP_BASE:#x} {flash}; TRCMUX_SEL {trcmux}; mailbox {mailbox}."
    )
    if (
        mode == "UND"
        and pc is not None
        and (pc & 0xFFFFFF00) == 0xFFFF0000
        and flash_ff
        and mux
    ):
        return f"{facts} Likely cause: {TRACE_PINS_MESSAGE}."
    if flash_ff and mux:
        return f"{facts} Probable cause: {TRACE_PINS_MESSAGE}."
    if flash_ff:
        return f"{facts} Likely cause: the flash is unreadable or blank with the trace pins released."
    return f"{facts} Likely cause: the loader did not answer (no loader in flash, or it crashed before its menu)."
