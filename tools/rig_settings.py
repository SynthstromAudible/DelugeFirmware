#!/usr/bin/env python3
"""Read and change the app-loader's settings on the rig's Deluge over the J-Link probe, with nobody at its buttons.

    tools/rig_settings.py backup DIR [--force]
    tools/rig_settings.py show
    tools/rig_settings.py dev-mode on|off [--reset] [--estate DIR]
    tools/rig_settings.py restore DIR [--reset]

The loader keeps its settings (dev mode, the auto-boot delay) as a 12-byte record at the start of the 64 KB settings
sector at flash offset 0x3C0000 (deluge-sdk deluge_image::settings: b"DSET", version 2, flags bit 0 dev mode, the
auto-boot byte, a reserved byte, a CRC-32 of the first 8 bytes). The changes are made on the device by the SDK's
settings writer (deluge-sdk `hw-tests/settings-writer`, `--writer` or $DELUGE_SETTINGS_WRITER), through the write the
loader's SETTINGS screen makes (deluge_loader::settings): the sector erased through the BSP's guarded flash map, the
encoded record programmed and read back. The writer writes nothing but that sector; this tool writes only RAM.

backup   reads the sector through the uncached mirror of the flash window into DIR, twice (the two reads must
         agree), with its SHA-256 in DIR/manifest.json and DIR/settings.bin.sha256. A DIR already holding a backup is
         refused without --force, which replaces it only once the new one is whole (tools/rig_flash.py's backup).
show     reads the sector and decodes the record as the loader does, or says it is blank or invalid.
dev-mode needs a backup that still matches its manifest in the estate dir (`--estate`, .superpowers/estate/
         dapp-v2-rig/ in the main checkout, backup in settings-backup/). In one J-Link session: the trace-pin
         preflight, the writer loaded straight into RAM, the request written (its magic last), the writer's answer
         read, and the sector read back and decoded. Dev mode is set on the stored settings, keeping the auto-boot; a
         blank or invalid record starts from the loader's defaults.
restore  checks the backup against its SHA-256 and writes it back: a record that decodes (and nothing after it) through
         the writer's WRITE-RECORD, an all-0xFF sector through its ERASE. Anything else is refused. The sector read
         back afterwards must match the backup.

The writer idles after its answer unless --reset, which has it reset the board through the watchdog. The loader reads
its settings as it boots: reset the board afterwards (`tools/rig_flash.py reset`, which stage-0 reads as a power-on
reset, or `tools/rig_flash.py wdt-reset`).

The writer's request and result blocks (deluge-sdk hw-tests/settings-writer/src/main.rs) are in data-retention RAM,
clear of the probe mailbox (0x2000F000..0x2000F110) and the slot writer's blocks (0x2000F200..0x2000F238):

    0x2000F300  request magic b"SERQ", written last       0x2000F320  result word: SERD ready, SEBZ busy,
    0x2000F304  op: 1 set dev mode, 2 write record,                   SEOK done, SENO refused
                3 erase                                   0x2000F324  the refusal code, 0 when done
    0x2000F308  set dev mode's argument: 1 on, 0 off      0x2000F328  the sector after: 0 blank, 1 a record,
    0x2000F30C  flags: 1 reset after                                  2 invalid
    0x2000F310  the record's 12 bytes, in flash order     0x2000F32C  its first 12 bytes, in flash order

Exit codes: 0 done (or read); 1 the writer refused, or the read-back is not what was asked; 2 refused here (no
backup, a backup that no longer matches or is neither a record nor blank, the trace pins); 3 the probe or the link
failed; 4 usage; 75 another run holds the rig (tools/rig_lock.py; --wait waits).
"""

from __future__ import annotations

import argparse
import enum
import os
import sys
import tempfile
import zlib
from collections.abc import Sequence
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import deluge_jlink
import probe_load
import rig_flash
import rig_lock
from rig_flash import LinkError, RigFlashError, Runner

EXIT_REFUSED = rig_flash.EXIT_REFUSED
EXIT_TOOL = rig_flash.EXIT_TOOL
EXIT_LINK = rig_flash.EXIT_LINK
EXIT_USAGE = rig_flash.EXIT_USAGE

MIRROR = rig_flash.MIRROR
# The settings sector (deluge_bsp::flash::SETTINGS_OFFSET) and how the backup reads it.
SETTINGS_OFFSET = 0x3C0000
SECTOR_LEN = 0x10000
SECTOR = rig_flash.Region("settings", SETTINGS_OFFSET, SECTOR_LEN)
SECTOR_AT = MIRROR + rig_flash.XIP + SETTINGS_OFFSET
BACKUP = rig_flash.Backup(
    regions=(SECTOR,), base=MIRROR + rig_flash.XIP, not_blank=None
)
BACKUP_DIR = "settings-backup"

# The record (deluge_image::settings).
RECORD_LEN = 12
MAGIC = b"DSET"
VERSION = 2
FLAG_DEV_MODE = 1
DEFAULT_AUTO_BOOT = 5
NEVER = 21

# The writer's blocks (see the module docstring).
REQUEST = 0x2000F300
RESULT = 0x2000F320
REQUEST_MAGIC = int.from_bytes(b"SERQ", "little")
READY = int.from_bytes(b"SERD", "little")
BUSY = int.from_bytes(b"SEBZ", "little")
DONE = int.from_bytes(b"SEOK", "little")
REFUSED = int.from_bytes(b"SENO", "little")
FLAG_RESET = 1
# Its ops (deluge_loader::settings).
OP_SET_DEV_MODE = 1
OP_WRITE_RECORD = 2
OP_ERASE = 3
# Its refusal codes (its `Refused::code`).
WRITER_REFUSALS = {
    1: "not an op the writer knows",
    2: "dev mode's argument is neither 0 nor 1",
    3: "the record to write does not decode",
    10: "the record did not read back as written",
    11: "the sector did not read back blank",
}

REQUESTED_MARKER = "rig-settings: request written"
FINISHED_MARKER = "rig-settings: the writer answered"
NEVER_READY_MARKER = "rig-settings: the writer never said it was ready"
NEVER_DONE_MARKER = "rig-settings: the writer never finished"
# The writer erases and programs one sector: seconds at most.
DONE_POLL_MS = 250
DONE_POLLS = 120
SESSION_TIMEOUT_S = 300.0


@dataclass(frozen=True)
class Settings:
    """The loader's settings: dev mode, and the auto-boot byte (0 instant, 1..20 seconds, 21 never)."""

    dev_mode: bool
    auto_boot: int


def encode_record(s: Settings) -> bytes:
    """`s` as the loader writes it: version 2."""
    payload = MAGIC + bytes(
        [VERSION, FLAG_DEV_MODE if s.dev_mode else 0, s.auto_boot, 0]
    )
    return payload + zlib.crc32(payload).to_bytes(4, "little")


def decode_record(data: bytes) -> Settings | None:
    """The settings a record holds, as the loader decodes it; None for anything it does not take."""
    if len(data) < RECORD_LEN or data[:4] != MAGIC:
        return None
    if int.from_bytes(data[8:12], "little") != zlib.crc32(data[:8]):
        return None
    if data[4] == 1:
        auto_boot = DEFAULT_AUTO_BOOT
    elif data[4] == VERSION:
        auto_boot = min(data[6], NEVER)
    else:
        return None
    return Settings(bool(data[5] & FLAG_DEV_MODE), auto_boot)


def describe_auto_boot(byte: int) -> str:
    return "instant" if byte == 0 else "never" if byte >= NEVER else f"{byte} s"


class Contents(enum.IntEnum):
    """What a sector holds; the values are the writer's result-block codes."""

    BLANK = 0
    RECORD = 1
    INVALID = 2


def classify(sector: bytes) -> tuple[Contents, Settings | None]:
    if sector == b"\xff" * len(sector):
        return Contents.BLANK, None
    s = decode_record(sector[:RECORD_LEN])
    return (Contents.RECORD, s) if s else (Contents.INVALID, None)


def describe(sector: bytes) -> str:
    kind, s = classify(sector)
    head = sector[:RECORD_LEN].hex()
    if kind is Contents.BLANK:
        return "blank: the loader reads its defaults (dev mode off, auto-boot 5 s)"
    if kind is Contents.INVALID:
        return f"invalid record {head}: the loader reads its defaults (dev mode off, auto-boot 5 s)"
    assert s is not None
    return f"record {head}: dev mode {'on' if s.dev_mode else 'off'}, auto-boot {describe_auto_boot(s.auto_boot)}"


# gdb scripts.


def _dump(path: Path) -> str:
    return f"dump binary memory {path} {SECTOR_AT:#x} {SECTOR_AT + SECTOR_LEN:#x}"


def show_commands(out: Path) -> list[str]:
    """gdb commands: the trace-pin preflight, then the sector read through the uncached mirror into `out`."""
    return [*probe_load.preflight_jlink(), _dump(out), "detach", "quit"]


def writer_commands(
    op: int, arg: int, record: bytes, flags: int, after: Path, rtt_addr: str | None
) -> list[str]:
    """gdb commands for one request to the writer ELF gdb was given, then the sector read back into `after`."""
    box, req = RESULT + MIRROR, REQUEST + MIRROR
    word = rig_flash._word
    unanswered = f"{word(box)} != {DONE:#x} && {word(box)} != {REFUSED:#x}"
    cmds = probe_load.preflight_jlink() + rig_flash.ram_load_commands()
    # Whatever an earlier run left in the result block must not read as this run's answer.
    cmds.append(f"set {word(box)} = 0x0")
    if rtt_addr:
        cmds.append(f"monitor exec SetRTTAddr {rtt_addr}")
    cmds += [
        "monitor go",
        f"monitor sleep {rig_flash.READY_WAIT_MS}",
        "monitor halt",
        *rig_flash._poll(
            f"{word(box)} != {READY:#x}", rig_flash.READY_POLL_MS, rig_flash.READY_POLLS
        ),
        f"if {word(box)} != {READY:#x}",
        f"  echo {NEVER_READY_MARKER}\\n",
        *rig_flash._indent(rig_flash._core_reads()),
        f"  {rig_flash._read(box)}",
        "  detach",
        "  quit 4",
        "end",
        f"set {word(req + 4)} = {op:#x}",
        f"set {word(req + 8)} = {arg:#x}",
        f"set {word(req + 12)} = {flags:#x}",
        *(
            f"set {word(req + 0x10 + i)} = {int.from_bytes(record[i : i + 4], 'little'):#x}"
            for i in range(0, RECORD_LEN, 4)
        ),
        f"set {word(req)} = {REQUEST_MAGIC:#x}",
        f"echo {REQUESTED_MARKER}\\n",
        *rig_flash._poll(unanswered, DONE_POLL_MS, DONE_POLLS),
        *(rig_flash._read(box + 4 * i) for i in range(6)),
        f"if {unanswered}",
        f"  echo {NEVER_DONE_MARKER}\\n",
        "  detach",
        "  quit 5",
        "end",
        f"echo {FINISHED_MARKER}\\n",
        _dump(after),
    ]
    if flags & FLAG_RESET:
        cmds += [
            "monitor go",
            f"monitor sleep {rig_flash.BOOT_WAIT_MS}",
            f"echo {rig_flash.BOOTED_MARKER}\\n",
            *rig_flash.boot_reads(),
        ]
    return cmds + ["detach", "quit"]


# Reading a transcript.


def _preflight(lines: Sequence[str]) -> None:
    try:
        verdict = probe_load.preflight_from_reads(lines)
    except probe_load.ReadError as exc:
        raise LinkError(
            f"the trace-pin preflight reads failed: {rig_flash._tail(lines)}"
        ) from exc
    if verdict.action is probe_load.Action.REFUSE:
        raise RigFlashError(verdict.message)
    if any(rig_flash.TIMED_OUT_MARKER in ln for ln in lines):
        raise LinkError(f"the J-Link session timed out: {rig_flash._tail(lines)}")


def _sector(path: Path, lines: Sequence[str]) -> bytes:
    data = path.read_bytes() if path.exists() else b""
    if len(data) != SECTOR_LEN:
        raise LinkError(
            f"read {len(data)} of {SECTOR_LEN} bytes of the sector: {rig_flash._tail(lines)}"
        )
    return data


@dataclass
class Outcome:
    """The writer's answer and the sector read back after it."""

    ok: bool
    message: str
    sector: bytes = b""
    boot: str | None = None
    rtt: list[str] = field(default_factory=list)


def _answer(lines: Sequence[str]) -> tuple[int, int]:
    """The writer's result word and code from a `writer_commands` transcript."""
    if any(NEVER_READY_MARKER in ln for ln in lines):
        reads = rig_flash.parse_reads(rig_flash._between(lines, NEVER_READY_MARKER))
        w = reads.get(f"{RESULT + MIRROR:#x}")
        raise LinkError(
            f"the settings writer never said it was ready: {rig_flash._core(reads)}; result word "
            f"{'not read' if w is None else f'{w:#010x}'}"
        )
    if not any(REQUESTED_MARKER in ln for ln in lines):
        raise LinkError(
            f"the session stopped before the request was written: {rig_flash._tail(lines)}"
        )
    reads = rig_flash.parse_reads(
        rig_flash._between(lines, REQUESTED_MARKER, rig_flash.BOOTED_MARKER)
    )
    state = reads.get(f"{RESULT + MIRROR:#x}")
    if any(NEVER_DONE_MARKER in ln for ln in lines):
        raise LinkError(
            f"the settings writer never finished: result word {'not read' if state is None else f'{state:#010x}'}"
        )
    if not any(FINISHED_MARKER in ln for ln in lines) or state is None:
        raise LinkError(
            f"the session stopped before the writer's answer was read: {rig_flash._tail(lines)}"
        )
    if state not in (DONE, REFUSED):
        raise LinkError(f"the result word reads {state:#010x}, not an answer")
    return state, reads.get(f"{RESULT + MIRROR + 4:#x}") or 0


# The operations.


def backup(out: Path, run: Runner, force: bool = False) -> dict:
    """Read the sector twice into `out`, never over a backup there unless `force` (rig_flash's backup)."""
    return rig_flash.backup(out, run, force, what=BACKUP)


def read_sector(run: Runner) -> bytes:
    with tempfile.TemporaryDirectory(prefix="rig-settings-") as tmp:
        path = Path(tmp) / "settings.bin"
        lines = run(show_commands(path), None, None, SESSION_TIMEOUT_S).lines
        _preflight(lines)
        return _sector(path, lines)


def show(run: Runner) -> str:
    """What the sector holds."""
    return describe(read_sector(run))


def _request(
    run: Runner,
    writer: Path,
    op: int,
    arg: int,
    record: bytes,
    reset: bool,
    rtt_addr: str | None,
) -> Outcome:
    """One request to the writer; the sector read back after its answer."""
    if not writer.exists():
        raise RigFlashError(
            f"no settings writer at {writer}: build deluge-sdk's hw-tests/settings-writer or pass --writer"
        )
    flags = FLAG_RESET if reset else 0
    with tempfile.TemporaryDirectory(prefix="rig-settings-") as tmp:
        after = Path(tmp) / "after.bin"
        session = run(
            writer_commands(op, arg, record, flags, after, rtt_addr),
            str(writer),
            rtt_addr,
            SESSION_TIMEOUT_S,
        )
        lines = session.lines
        _preflight(lines)
        state, code = _answer(lines)
        data = _sector(after, lines)
    if state == REFUSED:
        why = WRITER_REFUSALS.get(code, "not a code the writer gives")
        out = Outcome(
            False,
            f"the writer refused: code {code}, {why}; the sector reads back as {describe(data)}",
            data,
        )
    else:
        out = Outcome(True, f"the sector reads back as {describe(data)}", data)
    if any(rig_flash.BOOTED_MARKER in ln for ln in lines):
        out.boot = rig_flash.describe_boot(
            rig_flash.parse_reads(rig_flash._between(lines, rig_flash.BOOTED_MARKER))
        )
    out.rtt = [ln for ln in session.rtt if "SETTINGS-WRITER" in ln or "PANIC" in ln]
    return out


def dev_mode(
    on: bool,
    run: Runner,
    estate: Path,
    writer: Path,
    reset: bool,
    rtt_addr: str | None = None,
) -> Outcome:
    """Turn dev mode on or off through the writer, once the estate holds a backup that still matches."""
    kept = estate / BACKUP_DIR
    if not (kept / "manifest.json").exists():
        raise RigFlashError(
            f"no backup in {kept}: take one first with `rig_settings.py backup {kept}`"
        )
    rig_flash.verify_backup(kept, BACKUP.regions)
    out = _request(
        run, writer, OP_SET_DEV_MODE, int(on), bytes(RECORD_LEN), reset, rtt_addr
    )
    if out.ok:
        kind, s = classify(out.sector)
        if kind is not Contents.RECORD or s is None or s.dev_mode != on:
            out.ok = False
            out.message = f"the writer answered done, but {out.message}"
    return out


def restore(
    src: Path, run: Runner, writer: Path, reset: bool, rtt_addr: str | None = None
) -> Outcome:
    """Write the backed-up sector back: a record through WRITE-RECORD, a blank sector through ERASE."""
    rig_flash.verify_backup(src, BACKUP.regions)
    data = (src / SECTOR.file).read_bytes()
    rest_blank = data[RECORD_LEN:] == b"\xff" * (SECTOR_LEN - RECORD_LEN)
    kind, _ = classify(data)
    if kind is Contents.BLANK:
        op, record = OP_ERASE, bytes(RECORD_LEN)
    elif kind is Contents.RECORD and rest_blank:
        op, record = OP_WRITE_RECORD, data[:RECORD_LEN]
    else:
        raise RigFlashError(
            f"the backup in {src} is neither a record the loader writes nor a blank sector: {describe(data)}"
        )
    out = _request(run, writer, op, 0, record, reset, rtt_addr)
    if out.ok and out.sector != data:
        out.ok = False
        out.message = f"the writer answered done, but {out.message}, which does not match the backup"
    elif out.ok:
        out.message += ", which matches the backup"
    return out


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description="Read and change the app-loader's settings on the rig's Deluge."
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser(
        "backup", help="read the settings sector into DIR, with its SHA-256"
    )
    b.add_argument("dir", type=Path)
    b.add_argument(
        "--force", action="store_true", help="replace a backup DIR already holds"
    )
    s = sub.add_parser("show", help="decode the settings record")
    d = sub.add_parser(
        "dev-mode",
        help="turn the loader's dev mode on or off through the settings writer",
    )
    d.add_argument("state", choices=("on", "off"))
    d.add_argument(
        "--estate",
        type=Path,
        default=None,
        help="where the backup dev-mode needs lives",
    )
    r = sub.add_parser(
        "restore",
        help="write a backup of the settings sector back through the settings writer",
    )
    r.add_argument("dir", type=Path)
    for p in (d, r):
        p.add_argument(
            "--reset",
            action="store_true",
            help="have the writer reset the board through the watchdog",
        )
        p.add_argument(
            "--writer",
            type=Path,
            default=Path(os.environ.get("DELUGE_SETTINGS_WRITER", "settings-writer")),
            help="the settings writer ELF, the SDK's target/armv7a-none-eabihf/release/settings-writer"
            " (default $DELUGE_SETTINGS_WRITER)",
        )
    for p in (b, s, d, r):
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
        print(f"rig-settings: rtt: {line}", file=sys.stderr)
    print(f"rig-settings: {out.message}")
    if out.boot:
        print(f"rig-settings: after the reset: {out.boot}")


def run(args: argparse.Namespace) -> int:
    runner = rig_flash.JLinkRunner(args.host, args.gdb, args.server, args.jlinkscript)
    try:
        if args.cmd == "backup":
            m = backup(args.dir, runner, args.force)
            for r in m["regions"]:
                print(
                    f"rig-settings: {r['name']}: {r['length']} bytes at {r['offset']:#08x}, sha256 {r['sha256']}"
                )
            print(f"rig-settings: {describe((args.dir / SECTOR.file).read_bytes())}")
            return 0
        if args.cmd == "show":
            print(f"rig-settings: {show(runner)}")
            return 0
        rtt = (
            deluge_jlink.rtt_address(str(args.writer), deluge_jlink.DEFAULT_NM)
            if args.writer.exists()
            else None
        )
        if args.cmd == "dev-mode":
            estate = args.estate or rig_flash.default_estate()
            out = dev_mode(
                args.state == "on", runner, estate, args.writer, args.reset, rtt
            )
        else:
            out = restore(args.dir, runner, args.writer, args.reset, rtt)
        _say(out)
        return 0 if out.ok else EXIT_REFUSED
    except LinkError as exc:
        print(f"rig-settings: {exc}", file=sys.stderr)
        return EXIT_LINK
    except RigFlashError as exc:
        print(f"rig-settings: refused: {exc}", file=sys.stderr)
        return EXIT_TOOL


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    args.host = args.host or os.environ.get("DELUGE_PROBE_HOST")
    if not args.host:
        print(
            "rig-settings: no probe host: set $DELUGE_PROBE_HOST or pass --host",
            file=sys.stderr,
        )
        return EXIT_USAGE
    return rig_lock.guarded(
        args.host, f"rig_settings {args.cmd}", args.wait, lambda: run(args)
    )


if __name__ == "__main__":
    sys.exit(main())
