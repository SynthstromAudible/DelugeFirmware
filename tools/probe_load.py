"""Load an ELF onto the Deluge through the app-loader's menu, never around it.

The steps:
1. The probe writes a hold request into the loader's mailbox (deluge-sdk `deluge_image::probe`, in data-retention
   RAM, which no reset clears).
2. It resets the board through the watchdog.
3. It waits for the loader to answer that it holds in its menu, with SDRAM up and its caches clean.
4. It writes the ELF's segments through the uncached mirror: SDRAM ones where they run, SRAM ones (where the loader
   itself runs) into the loader's staging window.
5. It writes the launch request last.
6. The loader checks the request, moves the staged segments with its trampoline and branches.

SDRAM is configured in one place, the loader, and the branch gets the trampoline's cache maintenance.

This module is the plan and the command sequences; tools/deluge_jlink.py, tools/deluge_run.py and
tools/deluge_trace/capture.py drive a probe with them.
"""

from __future__ import annotations

import enum
import struct
import zlib
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

from deluge_trace.coresight import (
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
# The loader's refusal codes (the display's `CODE nn`); after one the mailbox returns to HELD.
REFUSAL_CODES = {
    31: "the request's CRC does not match",
    32: "no descriptors, or more than the loader takes",
    33: "a descriptor is not where the loader would put its segment",
    34: "the entry is misaligned or outside every segment",
    35: "the request is shorter than its count says",
    36: "a descriptor the hand-off could not route",
}
# How long the loader takes from the reset to its menu, then how often and how many times to look for its answer.
HOLD_WAIT_S = 3.0
HOLD_POLL_S = 0.25
HOLD_POLLS = 40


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
    segment and mailbox files into `files`."""
    box = MAILBOX + MIRROR
    cmds = [
        "monitor halt",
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
        "  echo deluge-probe-load: the loader never held\\n",
        *(f"  {c}" for c in diagnose_reads_jlink()[1:]),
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
        "maintenance flush register-cache",
        "echo deluge-probe-load: launch requested\\n",
    ]
    return cmds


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


def _read_jlink(addr: int) -> str:
    return f'printf "deluge-probe-load: %#x = %#x\\n", {addr:#x}, {_word(addr)}'


def preflight_reads_jlink() -> list[str]:
    """gdb commands that print `deluge-probe-load: <addr> = <value>` for JTTRCSEL, then the flash's first word."""
    return [_read_jlink(ICEREG_JTTRCSEL), _read_jlink(XIP_BASE)]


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
    """The probe-rs read of the mailbox's state word, which the driver repeats until it reads HELD."""
    return _read_probe_rs(base, MAILBOX + MIRROR)


def _read_probe_rs(base: Sequence[str], addr: int) -> list[str]:
    return [base[0], "read", *base[1:], "b32", f"{addr:#x}", "1"]


def preflight_reads_probe_rs(base: Sequence[str]) -> list[list[str]]:
    """probe-rs reads of JTTRCSEL, then the flash's first word."""
    return [_read_probe_rs(base, ICEREG_JTTRCSEL), _read_probe_rs(base, XIP_BASE)]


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
_VECTOR_WORDS = 4


def cpu_mode(cpsr: int) -> str:
    """The ARM mode named by CPSR[4:0]."""
    bits = cpsr & 0x1F
    return _MODES.get(bits, f"mode {bits:#x}")


def diagnose_reads_jlink() -> list[str]:
    """gdb commands that halt the core and print what `diagnose_hold_timeout` takes, each as `deluge-probe-load:
    <name> = <value>`: pc, cpsr, JTTRCSEL, the first flash words and the mailbox word."""
    cmds = [
        "monitor halt",
        'printf "deluge-probe-load: pc = %#x\\n", $pc',
        'printf "deluge-probe-load: cpsr = %#x\\n", $cpsr',
        _read_jlink(ICEREG_JTTRCSEL),
    ]
    cmds += [_read_jlink(XIP_BASE + 4 * i) for i in range(_VECTOR_WORDS)]
    return cmds + [_read_jlink(MAILBOX + MIRROR)]


def diagnose_reads_probe_rs(base: Sequence[str]) -> list[list[str]]:
    """probe-rs memory reads for the same diagnosis: JTTRCSEL, the first flash words, the mailbox word. The core's pc
    and cpsr come from the driver's own halt."""
    return [
        _read_probe_rs(base, ICEREG_JTTRCSEL),
        [base[0], "read", *base[1:], "b32", f"{XIP_BASE:#x}", str(_VECTOR_WORDS)],
        _read_probe_rs(base, MAILBOX + MIRROR),
    ]


def diagnose_hold_timeout(
    pc: int, cpsr: int, jttrcsel: int, vector_words: Sequence[int], mailbox_word: int
) -> str:
    """Say what the core was doing when the loader never answered HELD, and the likely cause."""
    mux = bool(jttrcsel & TRCMUX_SEL)
    flash_ff = bool(vector_words) and all(w == _FF for w in vector_words)
    mode = cpu_mode(cpsr)
    mailbox = _MAILBOX_NAMES.get(mailbox_word, f"{mailbox_word:#010x}")
    facts = (
        f"the loader did not hold within {HOLD_WAIT_S + HOLD_POLLS * HOLD_POLL_S:g} s: "
        f"core at {pc:#010x} in {mode} mode; "
        f"flash at {XIP_BASE:#x} {'reads all 0xFF' if flash_ff else 'is not all 0xFF'}; "
        f"TRCMUX_SEL {'set' if mux else 'clear'}; mailbox {mailbox}."
    )
    if mode == "UND" and (pc & 0xFFFFFF00) == 0xFFFF0000 and flash_ff and mux:
        return f"{facts} Likely cause: {TRACE_PINS_MESSAGE}."
    if flash_ff and mux:
        return f"{facts} Probable cause: {TRACE_PINS_MESSAGE}."
    if flash_ff:
        return f"{facts} Likely cause: the flash is unreadable or blank with the trace pins released."
    return f"{facts} Likely cause: the loader did not answer (no loader in flash, or it crashed before its menu)."
