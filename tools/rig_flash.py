#!/usr/bin/env python3
"""Install a .uf2 (a loader or an app) on the rig's Deluge over the J-Link probe, with nobody at its buttons.

    tools/rig_flash.py backup DIR [--force] [--against FULL-FLASH.bin]
    tools/rig_flash.py reset
    tools/rig_flash.py wdt-reset
    tools/rig_flash.py write FILE.uf2 [--no-reset] [--confirm-loader]
    tools/rig_flash.py restore DIR [--no-reset] [--confirm-loader]

The writing is done on the device by the SDK's slot writer (deluge-sdk `hw-tests/slot-writer`, `--writer`), which
runs the app-loader's own USB UPDATE checks and flash stores over the file: the family decides the target, an app
goes into the app slot and a loader into the boot slot the writer does not keep (the newest confirmed one, which
stage-0 falls back to). Every erase and program goes through deluge_loader::store's guard: nothing that starts below
boot slot A (stage-0's block at flash offset 0) and nothing outside the boot slots and the app slot is written. This
tool writes only RAM and the probe's registers itself.

backup   reads stage-0's block, both boot slots and the app slot through the flash window into DIR, each twice (the
         two reads must agree), with their sizes and SHA-256s in DIR/manifest.json and each SHA-256 beside its file
         (for sha256sum -c). A DIR already holding a backup is
         refused without --force; with --against each region must match its slice of a full-flash image.
reset    clears WOVF, pulses nRESET with J-Link Commander (`--commander`, JLinkExe), and says what booted and what
         became of each slot that was pending: stage-0 reads it as a power-on reset, so a pending loader gets its
         try, with the A/B rollback intact. It pulses only once WRCSR reads back with WOVF clear; a pulse that fails
         is followed by a second JLinkExe run that lets nRESET go, and says whether it did.
wdt-reset  resets through the watchdog with the slot writer's keyed writes, after the trace-pin preflight, and says
         what booted. Stage-0 reads it as a killed boot, so it rolls back from a pending slot: the recovery for a
         pending loader that hangs where its own watchdog does not reset it (the shim of a pending slot starts the
         watchdog, about 125 ms; stage-0 itself does not).
write    needs a backup in the estate dir (`--estate`, .superpowers/estate/dapp-v2-rig/ in the main checkout,
         backup in flash-backup/). With that dir missing or empty it takes one first; a backup there that no longer
         matches its manifest is refused, never replaced. Then, in one J-Link session: the trace-pin preflight
         (probe_load.preflight_jlink; flash reading all 0xFF refuses), a halt-only reset and the writer loaded
         straight into RAM, the .uf2 uploaded to SDRAM and the request block written (its magic last), the writer's
         answer read from its result block, and, unless --no-reset, after its watchdog reset what booted: the core's
         PC and mode, the probe mailbox, stage-0's boot-info word and the boot slots' sequence and confirm words.
restore  writes the backup's kept loader (its newest confirmed boot slot) and its app back through the same writer:
         the loader into the boot slot not now kept, as the newest, then the app, resetting only after the last.
         Stage-0's block is never written. An app slot holding no v2 DAPP image (a v1 one, say) is left as it is, so
         a restored v1 loader sits beside whatever v2 app was written last. It is for recovery only. A loader
         restore that would end in the writer's watchdog reset unconfirmed is refused (stage-0 would roll back from
         it at once): pass --confirm-loader, or --no-reset and then `reset`.

A watchdog reset reads to stage-0 as a killed boot: a newly written loader, pending, is rolled back from at the reset
that follows the write. `write --no-reset` then `reset` gives it its try. Where nRESET cannot be pulsed,
--confirm-loader has the writer confirm it as the loader confirms itself, so it boots at the writer's reset, with no
rollback from it.

The writer's request and result blocks (deluge-sdk hw-tests/slot-writer/src/main.rs) are in data-retention RAM,
which the watchdog reset keeps, between the probe mailbox (0x2000F000..0x2000F110) and the loader shim's RAM:

    0x2000F200  request magic b"SWRQ", written last       0x2000F220  result word: SWRD ready, SWBZ busy,
    0x2000F204  the .uf2's length                                     SWOK done, SWNO refused
    0x2000F208  its crc32 (zlib's)                        0x2000F224  the refusal code, 0 when done
    0x2000F20C  flags: 1 reset after, 2 confirm loader    0x2000F228  target: 1 app, 2 loader
                                                          0x2000F22C  flash offset written
                                                          0x2000F230  bytes written
                                                          0x2000F234  a loader's sequence

Exit codes: 0 written (or backed up); 1 the writer refused; 2 refused here (no backup, a bad file, trace pins);
3 the probe or the link failed; 4 usage; 75 another run holds the rig (tools/rig_lock.py; --wait waits).
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from collections.abc import Callable, Sequence
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import deluge_jlink
import probe_load
import rig_lock

REPO = Path(__file__).resolve().parent.parent
EXIT_REFUSED = 1
EXIT_TOOL = 2
EXIT_LINK = 3
EXIT_USAGE = 4

MIRROR = probe_load.MIRROR
XIP = probe_load.XIP_BASE
# The slot writer's blocks and buffer (see the module docstring).
REQUEST = 0x2000F200
RESULT = 0x2000F220
REQUEST_MAGIC = int.from_bytes(b"SWRQ", "little")
READY = int.from_bytes(b"SWRD", "little")
BUSY = int.from_bytes(b"SWBZ", "little")
DONE = int.from_bytes(b"SWOK", "little")
REFUSED = int.from_bytes(b"SWNO", "little")
FLAG_RESET = 1
FLAG_CONFIRM = 2
UF2_BUF = 0x0C400000
UF2_MAX = 0x4100 * 512
# The writer's refusal codes (its `Refused::code`).
WRITER_REFUSALS = {
    1: "the length is not whole 512-byte blocks within the buffer",
    2: "the uploaded bytes do not match the request's CRC",
    3: "no complete .uf2 file of this board's in the upload",
    10: "another board's file",
    11: "the file does not check out",
    12: "the file is bigger than where it goes",
    13: "a loader file, but no boot slot is valid",
    20: "the loader's variant is not this board's",
    21: "the loader is not a valid slot image",
    22: "no sequence above both boot slots'",
    23: "the protection is locked down: power-cycle the Deluge",
    24: "the boot region's protection could not be lifted",
    27: "the boot slot did not read back as written",
    28: "a boot slot write fell outside the slots",
    30: "the app is bigger than the app slot",
    31: "an app slot write fell outside the slots",
    32: "the app slot did not read back as written",
    40: "the confirm's lift was refused",
    42: "the confirm word did not read back",
    43: "the confirm word fell outside the slots",
}
# Codes the writer reserves and never sends: an erase or program failure shows as the read-back's (27, 42).
WRITER_RESERVED = (25, 26, 41)

# The UF2 format (deluge-sdk deluge_image::uf2) and the OLED Deluge's families.
UF2_BLOCK = 512
UF2_PAYLOAD = 256
UF2_START0, UF2_START1, UF2_END = 0x0A324655, 0x9E5D5157, 0x0AB16F30
UF2_FLAG_FAMILY = 0x2000
FAMILY_APP = 0xA799ECAC
FAMILY_LOADER = 0x51B02BFD

# The boot slots (deluge_image::slot) and the app slot (deluge_bsp::flash; the DAPP header, deluge_image::app).
SLOT_MAGIC = 0x544C5344
SLOT_HEADER = 0x100
SLOT_LEN = 0x70000
CONFIRMED = 0x434E464D
BOOT_SLOTS = (("A", 0x10000), ("B", 0x80000))
APP_SLOT = 0x100000
APP_SLOT_LEN = 0x2C0000
APP_MAGIC = 0x50504144
APP_VERSION = 2
APP_HEADER = 0x140


@dataclass(frozen=True)
class Region:
    """A stretch of flash the backup reads, by flash offset."""

    name: str
    offset: int
    length: int

    @property
    def file(self) -> str:
        return f"{self.name}.bin"


REGIONS = (
    Region("stage0", 0x000000, 0x10000),
    Region("slot-a", BOOT_SLOTS[0][1], SLOT_LEN),
    Region("slot-b", BOOT_SLOTS[1][1], SLOT_LEN),
    Region("app-slot", APP_SLOT, APP_SLOT_LEN),
)
MANIFEST = "manifest.json"
BACKUP_DIR = "flash-backup"

# WTCSR: the watchdog stopped (an image the probe halts may have left it running).
WTCSR, WDT_STOP = 0xFCFE0000, 0xA558
# WRCSR: the keyed write that clears WOVF (bit 7), the flag by which stage-0 reads a reset as the watchdog's.
WRCSR, WOVF_CLEAR, WOVF = 0xFCFE0004, 0xA500, 0x80
# The keyed writes that reset the board through the watchdog, as the slot writer makes them: WOVF cleared, the
# watchdog stopped, its count cleared, its reset enabled, then started at its fastest clock.
WDT_RESET = (
    (0xFCFE0004, 0xA500),
    (0xFCFE0000, 0xA558),
    (0xFCFE0002, 0x5A00),
    (0xFCFE0004, 0x5A40),
    (0xFCFE0000, 0xA578),
)
# Stage-0's boot-info word in data-retention RAM (deluge_image::slot): BOOT_INFO_TAG | slot << 8 | reason.
# The loader takes it (reads, then clears it) as it starts.
BOOT_INFO = 0x20000000
BOOT_INFO_TAG = 0x53300000
# Its reasons (deluge_image::slot::Reason): the name and how this tool says it.
BOOT_REASONS = {
    0: ("OnlyValid", "the only valid slot"),
    1: ("Newest", "the newest valid slot"),
    2: ("PendingTry", "its pending try"),
    3: (
        "RolledBack",
        "rolled back from the other slot, pending, whose last boot the watchdog killed",
    ),
    4: ("PendingRetry", "its pending retry, with no other valid slot"),
}
# How long nRESET is held low.
NRESET_LOW_MS = 100
# Each DMAC channel's CHCTRL (channels 0-7 from 0xE8200000 every 0x40, 8-15 from 0xE8200400, CHCTRL at +0x28) and
# the write that stops it (CLREN | SWRST): a halted image's rings must not write into the load.
DMA_CHCTRL = [0xE8200028 + ch * 0x40 for ch in range(8)] + [
    0xE8200428 + ch * 0x40 for ch in range(8)
]
DMA_STOP = 0x0000000A

# How long the writer takes to answer READY, to finish (a whole app slot: about 30 s of erase and program), and for
# the board to boot after its reset.
READY_WAIT_MS = 1000
READY_POLL_MS = 250
READY_POLLS = 40
DONE_POLL_MS = 500
DONE_POLLS = 360
BOOT_WAIT_MS = 5000
BACKUP_TIMEOUT_S = 300.0
WRITE_TIMEOUT_S = 900.0

REQUESTED_MARKER = "rig-flash: request written"
FINISHED_MARKER = "rig-flash: the writer answered"
NEVER_READY_MARKER = "rig-flash: the writer never said it was ready"
NEVER_DONE_MARKER = "rig-flash: the writer never finished"
BOOTED_MARKER = "rig-flash: after the reset"
TIMED_OUT_MARKER = "rig-flash: the session timed out"
BEFORE_MARKER = "rig-flash: before the reset"
WOVF_CLEARED_MARKER = "rig-flash: WOVF cleared"


class RigFlashError(RuntimeError):
    """Refused here: nothing was written."""


class LinkError(RigFlashError):
    """The probe or the link to it failed, or the writer never answered."""


# The UF2 file.


def uf2_encode(image: bytes, family: int) -> bytes:
    """`image` as UF2 blocks of `family`, as deluge_image::uf2::encode makes them."""
    chunks = [image[i : i + UF2_PAYLOAD] for i in range(0, len(image), UF2_PAYLOAD)]
    out = bytearray()
    for n, chunk in enumerate(chunks):
        block = struct.pack(
            "<8I",
            UF2_START0,
            UF2_START1,
            UF2_FLAG_FAMILY,
            n * UF2_PAYLOAD,
            len(chunk),
            n,
            len(chunks),
            family,
        )
        block += chunk + b"\x00" * (UF2_BLOCK - 4 - len(block) - len(chunk))
        out += block + struct.pack("<I", UF2_END)
    return bytes(out)


def check_uf2(data: bytes) -> None:
    """Refuse what is plainly not a .uf2 the writer can take: the writer checks the rest."""
    if not data or len(data) % UF2_BLOCK:
        raise RigFlashError(
            f"{len(data)} bytes is not whole {UF2_BLOCK}-byte UF2 blocks"
        )
    if len(data) > UF2_MAX:
        raise RigFlashError(
            f"{len(data)} bytes is more than the writer's buffer ({UF2_MAX})"
        )
    for at in range(0, len(data), UF2_BLOCK):
        m0, m1 = struct.unpack_from("<II", data, at)
        (end,) = struct.unpack_from("<I", data, at + UF2_BLOCK - 4)
        if (m0, m1, end) != (UF2_START0, UF2_START1, UF2_END):
            raise RigFlashError(f"the block at byte {at} is not a UF2 block")


# The slots' headers.


@dataclass(frozen=True)
class SlotHeader:
    sequence: int
    body_len: int
    confirmed: bool


def _u32(data: bytes, at: int) -> int:
    return struct.unpack_from("<I", data, at)[0]


def parse_slot(slot: bytes) -> SlotHeader | None:
    """A boot slot's header, if both its CRCs check out (as stage-0 checks it); None otherwise."""
    if (
        len(slot) < SLOT_HEADER
        or _u32(slot, 0) != SLOT_MAGIC
        or struct.unpack_from("<H", slot, 4)[0] != 1
    ):
        return None
    body_len = _u32(slot, 0x0C)
    if (
        _u32(slot, 0xF8) != zlib.crc32(slot[:0xF8])
        or not 0 < body_len <= SLOT_LEN - SLOT_HEADER
    ):
        return None
    if len(slot) < SLOT_HEADER + body_len or zlib.crc32(
        slot[SLOT_HEADER : SLOT_HEADER + body_len]
    ) != _u32(slot, 0x10):
        return None
    return SlotHeader(_u32(slot, 0x08), body_len, _u32(slot, 0xFC) == CONFIRMED)


def keep_slot(a: SlotHeader | None, b: SlotHeader | None) -> int | None:
    """The boot slot the writer keeps (deluge_loader::store::keep_slot): the newest valid confirmed slot, else the
    newest valid one, A on a tie; None with neither valid."""
    for want_confirmed in (True, False):
        seqs = [
            h.sequence if h and (h.confirmed or not want_confirmed) else None
            for h in (a, b)
        ]
        if seqs[0] is not None and (seqs[1] is None or seqs[1] <= seqs[0]):
            return 0
        if seqs[1] is not None:
            return 1
    return None


def slot_image(slot: bytes) -> bytes:
    """A valid slot's image: its header page and body."""
    h = parse_slot(slot)
    if h is None:
        raise RigFlashError("not a valid boot slot")
    return slot[: SLOT_HEADER + h.body_len]


def app_image(slot: bytes) -> bytes | None:
    """The app slot's image, when its DAPP v2 header checks out; None for anything else (a v1 image, an empty
    slot)."""
    if (
        len(slot) < APP_HEADER
        or _u32(slot, 0) != APP_MAGIC
        or struct.unpack_from("<H", slot, 4)[0] != APP_VERSION
    ):
        return None
    if _u32(slot, 0x13C) != zlib.crc32(slot[:0x13C]):
        return None
    image_len = _u32(slot, 0x10)
    if not APP_HEADER <= image_len <= min(len(slot), APP_SLOT_LEN):
        return None
    return slot[:image_len]


# gdb scripts.


def _word(addr: int) -> str:
    return f"*(unsigned int *){addr:#x}"


def _read(addr: int) -> str:
    return f'printf "rig-flash: %#x = %#x\\n", {addr:#x}, {_word(addr)}'


def _core_reads() -> list[str]:
    return [
        # A `monitor halt` runs behind gdb's back: without the flush $pc and $cpsr are those gdb cached.
        "maintenance flush register-cache",
        'printf "rig-flash: pc = %#x\\n", $pc',
        'printf "rig-flash: cpsr = %#x\\n", $cpsr',
    ]


def _indent(cmds: Sequence[str]) -> list[str]:
    return [f"  {c}" for c in cmds]


def _poll(cond: str, sleep_ms: int, polls: int) -> list[str]:
    """Run the core in steps of `sleep_ms` while `cond` holds, at most `polls` times; it ends halted."""
    return [
        "set $rf_polls = 0",
        f"while ({cond}) && $rf_polls < {polls}",
        "  monitor go",
        f"  monitor sleep {sleep_ms}",
        "  monitor halt",
        "  set $rf_polls = $rf_polls + 1",
        "end",
    ]


def _again(r: Region) -> str:
    return f"{r.name}.again.bin"


def backup_commands(
    out: Path, regions: Sequence[Region] = REGIONS, base: int = XIP
) -> list[str]:
    """gdb commands: the trace-pin preflight (which ends the session on a refusal), then each region read through
    the flash window at `base` into `out`, then each read again, for the backup to compare."""
    cmds = probe_load.preflight_jlink()
    for name in (lambda r: r.file, _again):
        cmds += [
            f"dump binary memory {out / name(r)} {base + r.offset:#x} {base + r.offset + r.length:#x}"
            for r in regions
        ]
    return cmds + ["detach", "quit"]


def ram_load_commands() -> list[str]:
    """gdb commands that load the ELF gdb was given straight into RAM: the JLinkScript's halt-only reset (the board's
    reset would run the ROM's boot instead), the watchdog stopped, the MMU and caches off, every DMA channel stopped,
    the load, then System mode with IRQ and FIQ masked."""
    cmds = [
        "monitor reset",
        f"monitor memU16 {WTCSR:#x} = {WDT_STOP:#x}",
        "monitor cp15 1, 0, 0, 0 = 0x00C50078",
        "monitor cp15 12, 0, 0, 0 = 0x20000000",
    ]
    cmds += [f"monitor memU32 {a:#010x} = {DMA_STOP:#010x}" for a in DMA_CHCTRL]
    return cmds + ["load", "set $cpsr = 0x1DF"]


def boot_reads() -> list[str]:
    """gdb commands that halt the core and print what booted: pc, cpsr, the probe mailbox, each boot slot's magic,
    sequence and confirm word and the app slot's magic, through the flash's uncached mirror."""
    cmds = ["monitor halt", *_core_reads(), _read(probe_load.MAILBOX + MIRROR)]
    return [
        *cmds,
        _read(BOOT_INFO + MIRROR),
        *slot_reads(),
        _read(MIRROR + XIP + APP_SLOT),
    ]


def slot_reads() -> list[str]:
    """gdb commands that print each boot slot's magic, sequence and confirm word through the flash's uncached
    mirror."""
    return [
        _read(MIRROR + XIP + off + w)
        for _, off in BOOT_SLOTS
        for w in (0x00, 0x08, 0xFC)
    ]


def reset_commands() -> list[str]:
    """gdb commands for the first half of a `reset`: the trace-pin preflight, the boot slots' state before, and WOVF
    cleared, so that stage-0 reads the nRESET pulse that follows as a power-on reset."""
    return [
        *probe_load.preflight_jlink(),
        f"echo {BEFORE_MARKER}\\n",
        *slot_reads(),
        f"monitor memU16 {WRCSR:#x} = {WOVF_CLEAR:#x}",
        f'printf "rig-flash: %#x = %#x\\n", {WRCSR:#x}, *(unsigned short *){WRCSR:#x}',
        f"echo {WOVF_CLEARED_MARKER}\\n",
        "detach",
        "quit",
    ]


def wdt_reset_commands() -> list[str]:
    """gdb commands that reset the board through the watchdog after the trace-pin preflight, as a hang of a pending
    loader would, then say what booted. Stage-0 reads it as a killed boot: it rolls back from a pending slot."""
    return [
        *probe_load.preflight_jlink(),
        *(f"monitor memU16 {a:#x} = {v:#x}" for a, v in WDT_RESET),
        "monitor go",
        f"monitor sleep {BOOT_WAIT_MS}",
        f"echo {BOOTED_MARKER}\\n",
        *boot_reads(),
        "detach",
        "quit",
    ]


def after_reset_commands() -> list[str]:
    """gdb commands for the second half of a `reset`, once the board has booted: what booted."""
    return [f"echo {BOOTED_MARKER}\\n", *boot_reads(), "detach", "quit"]


def pulse_commands() -> list[str]:
    """J-Link Commander commands that pull nRESET low, then let it go, without connecting to the core."""
    return ["r0", f"sleep {NRESET_LOW_MS}", "r1", "st", "qc"]


def release_commands() -> list[str]:
    """J-Link Commander commands that let nRESET go and log the pins: after a pulse that failed partway."""
    return ["r1", "st", "qc"]


def write_commands(
    uf2: Path, data: bytes, flags: int, rtt_addr: str | None
) -> list[str]:
    """gdb commands for one write of `uf2` (whose bytes are `data`) by the writer ELF gdb was given."""
    box, req = RESULT + MIRROR, REQUEST + MIRROR
    answered = f"{_word(box)} != {DONE:#x} && {_word(box)} != {REFUSED:#x}"
    cmds = probe_load.preflight_jlink() + ram_load_commands()
    # Whatever an earlier run left in the result block must not read as this run's answer.
    cmds.append(f"set {_word(box)} = 0x0")
    if rtt_addr:
        cmds.append(f"monitor exec SetRTTAddr {rtt_addr}")
    cmds += [
        "monitor go",
        f"monitor sleep {READY_WAIT_MS}",
        "monitor halt",
        *_poll(f"{_word(box)} != {READY:#x}", READY_POLL_MS, READY_POLLS),
        f"if {_word(box)} != {READY:#x}",
        f"  echo {NEVER_READY_MARKER}\\n",
        *_indent(_core_reads()),
        f"  {_read(box)}",
        "  detach",
        "  quit 4",
        "end",
        f"restore {uf2} binary {UF2_BUF + MIRROR:#x}",
        f"set {_word(req + 4)} = {len(data):#x}",
        f"set {_word(req + 8)} = {zlib.crc32(data):#x}",
        f"set {_word(req + 12)} = {flags:#x}",
        f"set {_word(req)} = {REQUEST_MAGIC:#x}",
        f"echo {REQUESTED_MARKER}\\n",
        *_poll(answered, DONE_POLL_MS, DONE_POLLS),
        *(_read(box + 4 * i) for i in range(6)),
        f"if {answered}",
        f"  echo {NEVER_DONE_MARKER}\\n",
        "  detach",
        "  quit 5",
        "end",
        f"echo {FINISHED_MARKER}\\n",
    ]
    if flags & FLAG_RESET:
        cmds += [
            "monitor go",
            f"monitor sleep {BOOT_WAIT_MS}",
            f"echo {BOOTED_MARKER}\\n",
            *boot_reads(),
        ]
    return cmds + ["detach", "quit"]


# Reading a transcript.

_LINE = re.compile(r"^rig-flash: (\w+) = (0x[0-9a-fA-F]+|\d+)\s*$", re.MULTILINE)


def parse_reads(lines: Sequence[str]) -> dict[str, int]:
    """The `rig-flash: <name> = <value>` lines: names are `pc`, `cpsr` or an address as gdb's `%#x` prints it."""
    return {m[1]: int(m[2], 0) for m in _LINE.finditer("\n".join(lines))}


def _between(lines: Sequence[str], start: str, end: str | None = None) -> list[str]:
    at = next(i for i, ln in enumerate(lines) if start in ln)
    rest = list(lines[at + 1 :])
    stop = next((i for i, ln in enumerate(rest) if end and end in ln), len(rest))
    return rest[:stop]


def _tail(lines: Sequence[str], n: int = 3) -> str:
    return " | ".join(ln.strip() for ln in lines[-n:] if ln.strip()) or "no output"


def _core(reads: dict[str, int]) -> str:
    pc, cpsr = reads.get("pc"), reads.get("cpsr")
    if pc is None or cpsr is None:
        return "core state not read"
    return f"core at {pc:#010x} ({_where(pc)}) in {probe_load.cpu_mode(cpsr)} mode"


def _where(pc: int) -> str:
    if 0x20020000 <= pc < 0x20300000:
        return "SRAM: the loader, or an app that runs there"
    if 0x0C000000 <= pc < 0x10000000:
        return "SDRAM: an app"
    if 0x18000000 <= pc < 0x1C000000:
        return "the flash window: stage-0 or a slot's shim"
    if pc >= 0xFFFF0000:
        return "the boot ROM"
    return "elsewhere"


_MAILBOX = {
    0: "empty",
    probe_load.HOLD_REQUEST: "PHLD, a hold request not taken",
    probe_load.HELD: "LHLD, the loader holding",
    probe_load.LAUNCH_REQUEST: "PLCH, a launch request not taken",
}


@dataclass
class Outcome:
    """The writer's answer, and what booted after its reset (when it reset)."""

    ok: bool
    code: int = 0
    target: str | None = None
    slot: str | None = None
    offset: int = 0
    nbytes: int = 0
    sequence: int = 0
    message: str = ""
    boot: str | None = None
    rtt: list[str] = field(default_factory=list)


def _slot_states(reads: dict[str, int]) -> dict[str, tuple[int, bool] | None]:
    """Each boot slot's (sequence, confirmed) from `slot_reads`, None where unread or no slot header."""
    states: dict[str, tuple[int, bool] | None] = {}
    for name, off in BOOT_SLOTS:
        magic, seq, word = (
            reads.get(f"{MIRROR + XIP + off + w:#x}") for w in (0x00, 0x08, 0xFC)
        )
        ok = magic == SLOT_MAGIC and seq is not None and word is not None
        states[name] = (seq, word == CONFIRMED) if ok else None
    return states


def describe_boot_info(word: int | None) -> str:
    """Stage-0's boot-info word as this tool says it."""
    if word is None:
        return "boot-info word not read"
    if word == 0:
        return "the boot-info word is 0: the loader takes it as it starts, so the slots' confirm words say what booted"
    slot, reason = (word >> 8) & 0xFF, word & 0xFF
    if word & 0xFFFF0000 != BOOT_INFO_TAG or slot > 1 or reason not in BOOT_REASONS:
        return f"boot-info word {word:#010x}, not one stage-0 writes"
    return f"stage-0 entered slot {'AB'[slot]}: {BOOT_REASONS[reason][1]} ({BOOT_REASONS[reason][0]})"


def describe_boot(reads: dict[str, int]) -> str:
    """What booted, from the reads `boot_reads` printed."""
    parts = [_core(reads)]
    mailbox = reads.get(f"{probe_load.MAILBOX + MIRROR:#x}")
    parts.append(
        f"mailbox {'not read' if mailbox is None else _MAILBOX.get(mailbox, f'{mailbox:#010x}')}"
    )
    parts.append(describe_boot_info(reads.get(f"{BOOT_INFO + MIRROR:#x}")))
    for name, state in _slot_states(reads).items():
        if state is None:
            parts.append(f"slot {name} not read or holds no slot header")
        else:
            parts.append(
                f"slot {name} seq {state[0]} {'confirmed' if state[1] else 'pending'}"
            )
    app = reads.get(f"{MIRROR + XIP + APP_SLOT:#x}")
    parts.append(
        "app slot not read"
        if app is None
        else "app slot holds a DAPP image"
        if app == APP_MAGIC
        else "app slot empty"
    )
    return "; ".join(parts) + "."


def boot_report(reads: dict[str, int], out: Outcome, confirm: bool) -> str:
    """What booted after the writer's reset, from the reads `boot_reads` printed."""
    text = describe_boot(reads)
    state = _slot_states(reads).get(out.slot or "")
    if out.target != "loader" or state is None:
        return text
    if state[1]:
        who = (
            "the writer confirmed it" if confirm else "it started and confirmed itself"
        )
        return f"{text} The new loader in slot {out.slot} is confirmed: {who}."
    return (
        f"{text} The new loader in slot {out.slot} is still pending: stage-0 reads the writer's watchdog reset as a"
        " killed boot, so it booted the confirmed slot. Give the new loader its try with `tools/rig_flash.py reset`"
        " (WOVF cleared, then nRESET), or write it with --confirm-loader."
    )


def reset_report(before: dict[str, int], after: dict[str, int]) -> str:
    """What a `reset` booted, and what became of each slot that was pending before it."""
    parts = [describe_boot(after)]
    was, now = _slot_states(before), _slot_states(after)
    for name, state in was.items():
        if state is None or state[1]:
            continue
        if now.get(name) and now[name][1]:
            parts.append(
                f"Slot {name} was pending and is confirmed now: it got its try and confirmed itself."
            )
        elif now.get(name):
            parts.append(
                f"Slot {name} is still pending: stage-0 rolled back from it, or it hung before confirming"
                " (a hang is rolled back from at the watchdog's reset)."
            )
    return " ".join(parts)


def parse_write(lines: Sequence[str], confirm: bool) -> Outcome:
    """The outcome of a `write_commands` session from its transcript. Raises RigFlashError for a preflight refusal and
    LinkError where the session stopped short."""
    try:
        verdict = probe_load.preflight_from_reads(lines)
    except probe_load.ReadError as exc:
        raise LinkError(
            f"the trace-pin preflight reads failed: {_tail(lines)}"
        ) from exc
    if verdict.action is probe_load.Action.REFUSE:
        raise RigFlashError(verdict.message)
    if any(NEVER_READY_MARKER in ln for ln in lines):
        reads = parse_reads(_between(lines, NEVER_READY_MARKER))
        word = reads.get(f"{RESULT + MIRROR:#x}")
        raise LinkError(
            f"the slot writer never said it was ready: {_core(reads)}; result word "
            f"{'not read' if word is None else f'{word:#010x}'}"
        )
    if not any(REQUESTED_MARKER in ln for ln in lines):
        raise LinkError(
            f"the session stopped before the request was written: {_tail(lines)}"
        )
    reads = parse_reads(_between(lines, REQUESTED_MARKER, BOOTED_MARKER))
    word = lambda i: reads.get(f"{RESULT + MIRROR + 4 * i:#x}")
    if any(NEVER_DONE_MARKER in ln for ln in lines):
        state = word(0)
        raise LinkError(
            f"the slot writer never finished within {DONE_POLLS * DONE_POLL_MS / 1000:g} s: result word "
            f"{'not read' if state is None else f'{state:#010x}'}"
        )
    if not any(FINISHED_MARKER in ln for ln in lines) or word(0) is None:
        raise LinkError(
            f"the session stopped before the writer's answer was read: {_tail(lines)}"
        )
    if word(0) == REFUSED:
        code = word(1) or 0
        why = WRITER_REFUSALS.get(code, "not a code the writer gives")
        out = Outcome(
            False, code=code, message=f"the writer refused: code {code}, {why}"
        )
    elif word(0) == DONE:
        target = {1: "app", 2: "loader"}.get(word(2) or 0)
        offset = word(3) or 0
        slot = (
            "app"
            if target == "app"
            else next((n for n, o in BOOT_SLOTS if o == offset), None)
        )
        out = Outcome(
            True,
            target=target,
            slot=slot,
            offset=offset,
            nbytes=word(4) or 0,
            sequence=word(5) or 0,
        )
        where = f"slot {slot}" if target == "loader" else "the app slot"
        seq = f", sequence {out.sequence}" if target == "loader" else ""
        out.message = (
            f"wrote the {target} into {where}: {out.nbytes} bytes at {offset:#08x}{seq}"
        )
    else:
        raise LinkError(f"the result word reads {word(0):#010x}, not an answer")
    if any(BOOTED_MARKER in ln for ln in lines):
        out.boot = boot_report(
            parse_reads(_between(lines, BOOTED_MARKER)), out, confirm
        )
    return out


# The J-Link session.


@dataclass
class Session:
    """A gdb session's transcript and the RTT lines read meanwhile."""

    lines: list[str]
    rtt: list[str]


# A runner takes (gdb script, ELF for gdb or None, RTT control block or None, timeout in s).
Runner = Callable[[Sequence[str], "str | None", "str | None", float], Session]


class JLinkRunner:
    """Runs a gdb script through a local J-Link GDB server attached to the rig's remote probe, reading RTT
    meanwhile."""

    def __init__(self, host: str, gdb: str, server: str | None, jlinkscript: str):
        self.select = f"IP={rig_lock.address(host)}"
        self.gdb, self.server, self.jlinkscript = gdb, server, jlinkscript

    def __call__(
        self,
        script: Sequence[str],
        elf: str | None,
        rtt_addr: str | None,
        timeout: float,
    ) -> Session:
        server = deluge_jlink.find_server(self.server)
        if not server:
            raise RigFlashError("JLinkGDBServerCLExe not found on PATH")
        if not os.path.exists(self.gdb):
            raise RigFlashError(f"gdb not found: {self.gdb}")
        if not os.path.exists(self.jlinkscript):
            raise RigFlashError(
                f"no J-Link script at {self.jlinkscript}: set DELUGE_JLINKSCRIPT or pass --jlinkscript"
            )
        try:
            deluge_jlink.require_free_gdb_port(deluge_jlink.GDB_PORT)
            deluge_jlink.require_free_rtt_port(deluge_jlink.default_rtt_port())
        except deluge_jlink.TargetError as busy:
            raise RigFlashError(str(busy)) from busy
        log: list[str] = []
        srv = subprocess.Popen(
            [
                *(
                    server,
                    "-if",
                    deluge_jlink.DEFAULT_INTERFACE,
                    "-device",
                    deluge_jlink.DEFAULT_DEVICE,
                ),
                *("-endian", "little", "-speed", deluge_jlink.DEFAULT_SPEED, "-nogui"),
                *(
                    "-port",
                    str(deluge_jlink.GDB_PORT),
                    "-rtttelnetport",
                    str(deluge_jlink.default_rtt_port()),
                ),
                *("-jlinkscriptfile", self.jlinkscript, "-select", self.select),
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
        stop = threading.Event()
        rtt: list[str] = []
        work = Path(tempfile.mkdtemp(prefix="rig-flash-"))
        try:
            threading.Thread(target=self._drain, args=(srv, log), daemon=True).start()
            deadline = time.time() + 30
            if not deluge_jlink.wait_for_server_line(
                "Connected to target", log, srv, deadline
            ):
                raise LinkError(
                    f"the J-Link GDB server never connected to the target: {_tail(log)}"
                )
            if not deluge_jlink.wait_for_port_listening(
                deluge_jlink.GDB_PORT, deadline
            ):
                raise LinkError("the J-Link GDB server never opened its port")
            if rtt_addr:
                threading.Thread(
                    target=self._read_rtt, args=(stop, rtt), daemon=True
                ).start()
            path = work / "rig-flash.gdb"
            header = [
                "set pagination off",
                "set confirm off",
                # The scripts cast with C types; a Rust ELF would otherwise switch gdb to Rust.
                "set language c",
                f"target extended-remote :{deluge_jlink.GDB_PORT}",
            ]
            path.write_text("\n".join([*header, *script]) + "\n")
            gdb = subprocess.Popen(
                [self.gdb, "-q", "-x", str(path), *([elf] if elf else [])],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                stdin=subprocess.DEVNULL,
                text=True,
            )
            try:
                out, _ = gdb.communicate(timeout=timeout)
                lines = out.splitlines()
            except subprocess.TimeoutExpired:
                gdb.kill()
                out, _ = gdb.communicate()
                lines = [*out.splitlines(), TIMED_OUT_MARKER]
            return Session([ln.rstrip() for ln in lines if ln.strip()], rtt)
        finally:
            stop.set()
            srv.send_signal(signal.SIGINT)
            try:
                srv.wait(5)
            except subprocess.TimeoutExpired:
                srv.kill()
            shutil.rmtree(work, ignore_errors=True)

    @staticmethod
    def _drain(srv: subprocess.Popen, log: list[str]) -> None:
        assert srv.stdout is not None
        for line in iter(srv.stdout.readline, ""):
            if line.strip() and not deluge_jlink.SERVER_NOISE.match(line):
                log.append(line.rstrip())

    @staticmethod
    def _read_rtt(stop: threading.Event, out: list[str]) -> None:
        """The RTT lines, reconnecting while the server drops readers until it finds the control block."""
        buf = ""
        while not stop.is_set():
            try:
                sock = socket.create_connection(
                    ("127.0.0.1", deluge_jlink.default_rtt_port()), timeout=1.0
                )
            except OSError:
                stop.wait(0.5)
                continue
            with sock:
                sock.settimeout(0.5)
                while not stop.is_set():
                    try:
                        chunk = sock.recv(4096)
                    except TimeoutError:
                        continue
                    except OSError:
                        break
                    if not chunk:
                        break
                    buf += chunk.decode("utf-8", "replace")
                    while "\n" in buf:
                        line, buf = buf.split("\n", 1)
                        line = line.rstrip("\r")
                        if line and not deluge_jlink.RTT_NOISE.match(line):
                            out.append(line)
            stop.wait(0.5)


# The operations.


def _sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


@dataclass(frozen=True)
class Backup:
    """What a backup reads: the regions, the window they are read through, and the region that must not read all
    0xFF (stage-0's block: a flash that reads blank there is not being read), if any."""

    regions: Sequence[Region] = REGIONS
    base: int = XIP
    not_blank: Region | None = REGIONS[0]


# The backup a write needs: stage-0's block, both boot slots and the app slot.
FLASH_BACKUP = Backup()


def backup(
    out: Path,
    run: Runner,
    force: bool = False,
    against: Path | None = None,
    what: Backup = FLASH_BACKUP,
) -> dict:
    """Read the regions, each twice, into a new dir beside `out`, and put it in `out`'s place only once its manifest
    is written: a backup that fails leaves `out` as it was. An `out` already holding files is refused unless
    `force`. With `against`, a full-flash image, each region must match its slice of it. Each region's file has its
    SHA-256 in the manifest, and beside it as `sha256sum -c` reads it."""
    if out.exists() and not out.is_dir():
        raise RigFlashError(f"{out} is not a directory")
    if out.exists() and any(out.iterdir()) and not force:
        what = "a backup" if (out / MANIFEST).exists() else "files"
        raise RigFlashError(
            f"{out} already holds {what}: pass --force to replace it, or another DIR"
        )
    image = against.read_bytes() if against else None
    out.parent.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f".{out.name}.new-", dir=out.parent))
    try:
        manifest = _read_backup(work, run, image, against, what)
        if out.exists():
            old = Path(tempfile.mkdtemp(prefix=f".{out.name}.old-", dir=out.parent))
            out.rename(old / out.name)
            work.rename(out)
            shutil.rmtree(old, ignore_errors=True)
        else:
            work.rename(out)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return manifest


def _read_backup(
    out: Path, run: Runner, image: bytes | None, against: Path | None, what: Backup
) -> dict:
    """Read the regions into the new dir `out` and write its manifest there."""
    try:
        session = run(
            backup_commands(out, what.regions, what.base), None, None, BACKUP_TIMEOUT_S
        )
        try:
            verdict = probe_load.preflight_from_reads(session.lines)
        except probe_load.ReadError as exc:
            raise LinkError(
                f"the trace-pin preflight reads failed: {_tail(session.lines)}"
            ) from exc
        if verdict.action is probe_load.Action.REFUSE:
            raise RigFlashError(verdict.message)
        regions = []
        for r in what.regions:
            path, again = out / r.file, out / _again(r)
            got = path.stat().st_size if path.exists() else 0
            if got != r.length:
                raise LinkError(
                    f"{r.name}: read {got} of {r.length} bytes: {_tail(session.lines)}"
                )
            data = path.read_bytes()
            if not again.exists() or again.read_bytes() != data:
                raise LinkError(
                    f"{r.name}: two reads differ: the link is not reading the flash reliably"
                )
            if image is not None and image[r.offset : r.offset + r.length] != data:
                raise RigFlashError(f"{r.name} does not match its slice of {against}")
            sha = hashlib.sha256(data).hexdigest()
            (out / f"{r.file}.sha256").write_text(f"{sha}  {r.file}\n")
            regions.append(
                {
                    "name": r.name,
                    "offset": r.offset,
                    "length": r.length,
                    "file": r.file,
                    "sha256": sha,
                }
            )
    finally:
        for r in what.regions:
            (out / _again(r)).unlink(missing_ok=True)
    blank = what.not_blank
    if blank and (out / blank.file).read_bytes() == b"\xff" * blank.length:
        raise RigFlashError(f"{blank.name} reads all 0xFF: not a backup to keep")
    manifest = {
        "created": datetime.datetime.now(datetime.timezone.utc).isoformat(
            timespec="seconds"
        ),
        "regions": regions,
    }
    if against:
        manifest["matches"] = against.name
    (out / MANIFEST).write_text(json.dumps(manifest, indent=2) + "\n")
    return manifest


def verify_backup(src: Path, regions: Sequence[Region] = REGIONS) -> dict:
    """The backup's manifest, once every region's file matches it."""
    try:
        manifest = json.loads((src / MANIFEST).read_text())
    except (OSError, ValueError) as exc:
        raise RigFlashError(f"no backup in {src}") from exc
    names = [(r["name"], r["offset"], r["length"]) for r in manifest.get("regions", [])]
    if names != [(r.name, r.offset, r.length) for r in regions]:
        raise RigFlashError(
            f"the backup in {src} does not hold the regions this tool reads"
        )
    for r in manifest["regions"]:
        path = src / r["file"]
        if (
            not path.exists()
            or path.stat().st_size != r["length"]
            or _sha256(path) != r["sha256"]
        ):
            raise RigFlashError(f"{r['name']} in {src} no longer matches its manifest")
    return manifest


def write(
    uf2: Path,
    run: Runner,
    estate: Path,
    writer: Path,
    reset: bool,
    confirm: bool,
    rtt_addr: str | None = None,
) -> Outcome:
    """Write `uf2` through the slot writer. The estate's backup is taken first when its dir is missing or empty; one
    that no longer matches its manifest is refused, never replaced: the flash may already have changed since."""
    data = uf2.read_bytes()
    check_uf2(data)
    if not writer.exists():
        raise RigFlashError(
            f"no slot writer at {writer}: build deluge-sdk's hw-tests/slot-writer or pass --writer"
        )
    kept = estate / BACKUP_DIR
    if kept.exists() and not kept.is_dir():
        raise RigFlashError(f"{kept} is not a directory: no backup can be kept there")
    if not kept.exists() or not any(kept.iterdir()):
        print(
            f"rig-flash: no backup in {kept}: backing up the flash first",
            file=sys.stderr,
        )
        backup(kept, run)
    else:
        try:
            verify_backup(kept)
        except RigFlashError as exc:
            raise RigFlashError(
                f"{exc}; it is not replaced, since the flash may have changed since it was taken: check it, or move"
                " it aside for a new one"
            ) from exc
    flags = (FLAG_RESET if reset else 0) | (FLAG_CONFIRM if confirm else 0)
    session = run(
        write_commands(uf2, data, flags, rtt_addr),
        str(writer),
        rtt_addr,
        WRITE_TIMEOUT_S,
    )
    out = parse_write(session.lines, confirm)
    out.rtt = [ln for ln in session.rtt if "SLOT-WRITER" in ln or "PANIC" in ln]
    return out


# Pulls nRESET low then high: no arguments.
Pulser = Callable[[], None]


def reset(
    run: Runner, pulse: Pulser, sleep: Callable[[float], None] = time.sleep
) -> str:
    """Reset the board as a power-on reset would look to stage-0: WOVF cleared, then nRESET pulsed. A pending loader
    gets its try, with the A/B rollback intact. Returns what booted."""
    first = run(reset_commands(), None, None, BACKUP_TIMEOUT_S).lines
    try:
        verdict = probe_load.preflight_from_reads(first)
    except probe_load.ReadError as exc:
        raise LinkError(
            f"the trace-pin preflight reads failed: {_tail(first)}"
        ) from exc
    if verdict.action is probe_load.Action.REFUSE:
        raise RigFlashError(verdict.message)
    _timed_out(first)
    if not any(WOVF_CLEARED_MARKER in ln for ln in first):
        raise LinkError(
            f"the session stopped before WOVF was cleared and read back: {_tail(first)}"
        )
    before = parse_reads(_between(first, BEFORE_MARKER, WOVF_CLEARED_MARKER))
    wrcsr = before.get(f"{WRCSR:#x}")
    if wrcsr is None or wrcsr & WOVF:
        got = "not read" if wrcsr is None else f"{wrcsr:#x}"
        raise LinkError(
            f"WOVF did not clear (WRCSR {got}): stage-0 would read the pulse as a watchdog reset"
        )
    pulse()
    sleep(BOOT_WAIT_MS / 1000)
    second = run(after_reset_commands(), None, None, BACKUP_TIMEOUT_S).lines
    _timed_out(second)
    if not any(BOOTED_MARKER in ln for ln in second):
        raise LinkError(f"the session after the reset stopped short: {_tail(second)}")
    return reset_report(before, parse_reads(_between(second, BOOTED_MARKER)))


def _timed_out(lines: Sequence[str]) -> None:
    if any(TIMED_OUT_MARKER in ln for ln in lines):
        raise LinkError(f"the J-Link session timed out: {_tail(lines)}")


def wdt_reset(run: Runner) -> str:
    """Reset the board through the watchdog, as a hung pending loader is reset: stage-0 rolls back from a pending
    slot. Returns what booted."""
    lines = run(wdt_reset_commands(), None, None, BACKUP_TIMEOUT_S).lines
    try:
        verdict = probe_load.preflight_from_reads(lines)
    except probe_load.ReadError as exc:
        raise LinkError(
            f"the trace-pin preflight reads failed: {_tail(lines)}"
        ) from exc
    if verdict.action is probe_load.Action.REFUSE:
        raise RigFlashError(verdict.message)
    _timed_out(lines)
    if not any(BOOTED_MARKER in ln for ln in lines):
        raise LinkError(f"the session stopped before the boot was read: {_tail(lines)}")
    return describe_boot(parse_reads(_between(lines, BOOTED_MARKER)))


class JLinkPulse:
    """Pulses nRESET through the rig's probe with J-Link Commander, which drives the pin without connecting to the
    core. The Deluge's nRESET is on the debug header's pin 10."""

    def __init__(self, host: str, exe: str | None):
        self.ip = rig_lock.address(host)
        self.exe = exe

    def _commander(self, exe: str, commands: Sequence[str]) -> tuple[int | None, str]:
        """Run `commands` in J-Link Commander: its exit code (None when it timed out) and its last lines."""
        with tempfile.TemporaryDirectory(prefix="rig-flash-pulse-") as tmp:
            script = Path(tmp) / "pulse.jlink"
            script.write_text("\n".join(commands) + "\n")
            argv = [
                exe,
                "-IP",
                self.ip,
                "-NoGui",
                "1",
                "-AutoConnect",
                "0",
                "-ExitOnError",
                "1",
            ]
            try:
                done = subprocess.run(
                    [*argv, "-CommandFile", str(script)],
                    stdin=subprocess.DEVNULL,
                    capture_output=True,
                    text=True,
                    timeout=60,
                    check=False,
                )
            except subprocess.TimeoutExpired:
                return None, "timed out after 60 s"
        return done.returncode, _tail(done.stdout.splitlines())

    def __call__(self) -> None:
        exe = self.exe or shutil.which("JLinkExe")
        if not exe:
            raise RigFlashError("JLinkExe not found on PATH: pass --commander")
        code, said = self._commander(exe, pulse_commands())
        if code == 0:
            return
        # nRESET may be left low: let it go, and say whether that worked.
        rcode, rsaid = self._commander(exe, release_commands())
        released = "released" if rcode == 0 else "NOT released (power-cycle the Deluge)"
        raise LinkError(
            f"JLinkExe could not pulse nRESET: {said}; nRESET {released}: {rsaid}"
        )


def restore(
    src: Path,
    run: Runner,
    estate: Path,
    writer: Path,
    reset: bool,
    confirm: bool,
    rtt_addr: str | None = None,
) -> list[Outcome]:
    """Write the backup's kept loader, then its app, back through the writer; stage-0's block never."""
    verify_backup(src)
    a, b = (src / "slot-a.bin").read_bytes(), (src / "slot-b.bin").read_bytes()
    keep = keep_slot(parse_slot(a), parse_slot(b))
    jobs: list[tuple[str, bytes]] = []
    if keep is None:
        print(
            "rig-flash: the backup holds no valid boot slot: no loader to put back",
            file=sys.stderr,
        )
    else:
        jobs.append(("loader", uf2_encode(slot_image((a, b)[keep]), FAMILY_LOADER)))
    app = app_image((src / "app-slot.bin").read_bytes())
    if app is None:
        print(
            "rig-flash: the backed-up app slot holds no DAPP v2 image the writer takes: the app slot is left as it is",
            file=sys.stderr,
        )
    else:
        jobs.append(("app", uf2_encode(app, FAMILY_APP)))
    if not jobs:
        raise RigFlashError(f"nothing in {src} to restore")
    if keep is not None and reset and not confirm:
        # Stage-0 reads the writer's watchdog reset as a killed boot, and rolls back from the pending loader at once.
        raise RigFlashError(
            "a restored loader is pending, and the writer's watchdog reset would roll back from it at once: pass "
            "--confirm-loader, or --no-reset and then `rig_flash.py reset`"
        )
    outs = []
    with tempfile.TemporaryDirectory(prefix="rig-flash-restore-") as tmp:
        for i, (name, data) in enumerate(jobs):
            path = Path(tmp) / f"restore-{name}.uf2"
            path.write_bytes(data)
            last = i == len(jobs) - 1
            out = write(path, run, estate, writer, reset and last, confirm, rtt_addr)
            outs.append(out)
            if not out.ok:
                break
    return outs


def default_estate() -> Path:
    """.superpowers/estate/dapp-v2-rig/ in the main checkout, which a worktree shares."""
    try:
        common = subprocess.run(
            [
                "git",
                "-C",
                str(REPO),
                "rev-parse",
                "--path-format=absolute",
                "--git-common-dir",
            ],
            capture_output=True,
            text=True,
            check=True,
        ).stdout.strip()
        root = Path(common).parent
    except (OSError, subprocess.CalledProcessError):
        root = REPO
    return root / ".superpowers" / "estate" / "dapp-v2-rig"


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description="Install a .uf2 on the rig's Deluge through the probe's slot writer."
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser(
        "backup", help="read stage-0's block, the boot slots and the app slot into DIR"
    )
    b.add_argument("dir", type=Path)
    b.add_argument(
        "--force", action="store_true", help="replace a backup DIR already holds"
    )
    b.add_argument(
        "--against",
        type=Path,
        default=None,
        help="a full-flash image each region must match its slice of",
    )
    z = sub.add_parser(
        "reset",
        help="clear WOVF and pulse nRESET, so a pending loader gets its try, and say what booted",
    )
    z.add_argument(
        "--commander", default=None, help="path to JLinkExe (J-Link Commander)"
    )
    d = sub.add_parser(
        "wdt-reset",
        help="reset through the watchdog, as a hung pending loader is: stage-0 rolls back from a pending slot",
    )
    w = sub.add_parser("write", help="write a .uf2 through the slot writer")
    w.add_argument("file", type=Path)
    r = sub.add_parser(
        "restore", help="write a backup's loader and app back through the slot writer"
    )
    r.add_argument("dir", type=Path)
    for p in (w, r):
        p.add_argument(
            "--no-reset",
            action="store_true",
            help="leave the writer idle instead of resetting",
        )
        p.add_argument(
            "--confirm-loader",
            action="store_true",
            help="confirm a written loader, so it boots after the watchdog reset with no rollback from it",
        )
        p.add_argument(
            "--writer",
            type=Path,
            default=Path(os.environ.get("DELUGE_SLOT_WRITER", "slot-writer")),
            help="the slot writer ELF, the SDK's target/armv7a-none-eabihf/release/slot-writer (default $DELUGE_SLOT_WRITER)",
        )
        p.add_argument(
            "--estate",
            type=Path,
            default=None,
            help="where the backup taken before a write lives",
        )
    for p in (b, z, d, w, r):
        p.add_argument(
            "--host", default=None, help="the probe's Pi (default $DELUGE_PROBE_HOST)"
        )
        p.add_argument("--gdb", default=deluge_jlink.DEFAULT_GDB)
        p.add_argument("--server", default=None, help="path to JLinkGDBServerCLExe")
        p.add_argument("--jlinkscript", default=deluge_jlink.DEFAULT_JLINKSCRIPT)
        rig_lock.add_argument(p)
    return ap


def _say(out: Outcome) -> None:
    for line in out.rtt:
        print(f"rig-flash: rtt: {line}", file=sys.stderr)
    print(f"rig-flash: {out.message}")
    if out.boot:
        print(f"rig-flash: after the reset: {out.boot}")


def run(args: argparse.Namespace) -> int:
    runner = JLinkRunner(args.host, args.gdb, args.server, args.jlinkscript)
    try:
        if args.cmd == "backup":
            m = backup(args.dir, runner, args.force, args.against)
            for r in m["regions"]:
                print(
                    f"rig-flash: {r['name']}: {r['length']} bytes at {r['offset']:#08x}, sha256 {r['sha256']}"
                )
            return 0
        if args.cmd == "wdt-reset":
            print(f"rig-flash: after the watchdog reset: {wdt_reset(runner)}")
            return 0
        if args.cmd == "reset":
            print(
                f"rig-flash: after the reset: {reset(runner, JLinkPulse(args.host, args.commander))}"
            )
            return 0
        estate = args.estate or default_estate()
        rtt = (
            deluge_jlink.rtt_address(str(args.writer), deluge_jlink.DEFAULT_NM)
            if args.writer.exists()
            else None
        )
        then_reset, confirm = not args.no_reset, args.confirm_loader
        if args.cmd == "write":
            outs = [
                write(args.file, runner, estate, args.writer, then_reset, confirm, rtt)
            ]
        else:
            outs = restore(
                args.dir, runner, estate, args.writer, then_reset, confirm, rtt
            )
        for out in outs:
            _say(out)
        return 0 if all(o.ok for o in outs) else EXIT_REFUSED
    except LinkError as exc:
        print(f"rig-flash: {exc}", file=sys.stderr)
        return EXIT_LINK
    except RigFlashError as exc:
        print(f"rig-flash: refused: {exc}", file=sys.stderr)
        return EXIT_TOOL


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    args.host = args.host or os.environ.get("DELUGE_PROBE_HOST")
    if not args.host:
        print(
            "rig-flash: no probe host: set $DELUGE_PROBE_HOST or pass --host",
            file=sys.stderr,
        )
        return EXIT_USAGE
    return rig_lock.guarded(
        args.host, f"rig_flash {args.cmd}", args.wait, lambda: run(args)
    )


if __name__ == "__main__":
    sys.exit(main())
