"""Tests for rig_settings.py: `python3 -m unittest test_rig_settings` (from tools/).

Gate rig-settings:
    the probe's loader-settings tool backs up the 64 KB settings sector (read twice, SHA-256 kept, never over a
    backup) before it will change it; it reads the sector through the uncached mirror and decodes the record as the
    loader does; dev-mode goes through the SDK's settings writer (loaded into RAM after the trace-pin preflight, the
    request magic written last) and is reported from a read-back of the sector; a restore writes a backed-up record
    back, or erases for a blank backup, and refuses anything else; the tool never writes a flash address itself.
    With $DELUGE_SDK set, the constants copied here are compared with the SDK's sources.
"""

import contextlib
import hashlib
import io
import os
import re
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

import probe_load
import rig_flash
import rig_lock
import rig_settings

SET_RE = re.compile(r"^set \*\(unsigned int \*\)(0x[0-9a-f]+) = (0x[0-9a-f]+)$")
DUMP_RE = re.compile(r"^dump binary memory (\S+) (0x[0-9a-f]+) (0x[0-9a-f]+)$")
SECTOR = 0x10000
# The rig's record: v2, dev mode off, auto-boot byte 0 (instant).
RIG = bytes.fromhex("44534554020000000bdac7e2")
SDK = os.environ.get("DELUGE_SDK")

PREFLIGHT_OK = [
    f"deluge-probe-load: {probe_load.ICEREG_JTTRCSEL:#x} = 0x0",
    f"deluge-probe-load: {probe_load.XIP_BASE:#x} = 0xea000006",
]
RESULT = rig_settings.RESULT + rig_flash.MIRROR
SECTOR_AT = rig_flash.MIRROR + rig_flash.XIP + rig_settings.SETTINGS_OFFSET


def sector(head: bytes = b"") -> bytes:
    return head + b"\xff" * (SECTOR - len(head))


def record(dev_mode: bool, auto_boot: int, version: int = 2) -> bytes:
    payload = b"DSET" + bytes([version, int(dev_mode), auto_boot, 0])
    return payload + zlib.crc32(payload).to_bytes(4, "little")


def result_reads(state, code=0, stored=1, head=RIG) -> list[str]:
    words = [
        state,
        code,
        stored,
        *(int.from_bytes(head[i : i + 4], "little") for i in (0, 4, 8)),
    ]
    return [f"rig-flash: {RESULT + 4 * i:#x} = {w:#x}" for i, w in enumerate(words)]


class FakeRun:
    """Stands in for the J-Link session. The flash is one sector: a dump of it is written as it holds it, and a
    writer script answers as the writer would, changing the sector as asked."""

    def __init__(
        self,
        flash: bytes,
        refuse: int = 0,
        stuck: bool = False,
        second: bytes | None = None,
    ):
        self.flash = flash
        self.refuse, self.stuck, self.second = refuse, stuck, second
        self.scripts: list[list[str]] = []
        self.elfs: list[str | None] = []

    def __call__(self, script, elf, rtt_addr, timeout):
        self.scripts.append(list(script))
        self.elfs.append(elf)
        sets = {
            int(m[1], 16): int(m[2], 16) for ln in script if (m := SET_RE.match(ln))
        }
        req = rig_settings.REQUEST + rig_flash.MIRROR
        out = list(PREFLIGHT_OK)
        if sets.get(req) == rig_settings.REQUEST_MAGIC:
            op = sets[req + 4]
            rec = b"".join(
                sets.get(req + 0x10 + 4 * i, 0).to_bytes(4, "little") for i in range(3)
            )
            if self.refuse:
                state, code = rig_settings.REFUSED, self.refuse
            else:
                state, code = rig_settings.DONE, 0
                if not self.stuck:
                    if op == rig_settings.OP_SET_DEV_MODE:
                        cur = rig_settings.decode_record(self.flash[:12])
                        ab = cur.auto_boot if cur else 5
                        self.flash = sector(record(bool(sets[req + 8]), ab))
                    elif op == rig_settings.OP_WRITE_RECORD:
                        self.flash = sector(rec)
                    elif op == rig_settings.OP_ERASE:
                        self.flash = sector()
            out += [
                rig_settings.REQUESTED_MARKER,
                *result_reads(
                    state,
                    code,
                    rig_settings.classify(self.flash)[0].value,
                    self.flash[:12],
                ),
                rig_settings.FINISHED_MARKER,
            ]
        seen = False
        for ln in script:
            if m := DUMP_RE.match(ln):
                start, end = int(m[2], 16), int(m[3], 16)
                assert (start, end) == (SECTOR_AT, SECTOR_AT + SECTOR), ln
                data = self.second if (seen and self.second is not None) else self.flash
                seen = True
                Path(m[1]).write_bytes(data)
        return rig_flash.Session(out, ["INFO settings-writer starting"])


class Record(unittest.TestCase):
    def test_the_rig_s_record_decodes_as_the_loader_reads_it(self):
        s = rig_settings.decode_record(RIG)
        self.assertEqual(s, rig_settings.Settings(dev_mode=False, auto_boot=0))
        self.assertEqual(rig_settings.encode_record(s), RIG)
        self.assertEqual(rig_settings.describe_auto_boot(0), "instant")
        self.assertEqual(rig_settings.describe_auto_boot(7), "7 s")
        self.assertEqual(rig_settings.describe_auto_boot(21), "never")

    def test_a_v1_record_reads_as_the_five_second_countdown(self):
        self.assertEqual(
            rig_settings.decode_record(record(True, 0, version=1)),
            rig_settings.Settings(True, 5),
        )

    def test_a_torn_unknown_or_blank_record_does_not_decode(self):
        torn = bytearray(RIG)
        torn[9] ^= 1
        for bad in (
            bytes(torn),
            record(False, 0, version=3),
            b"\xff" * 12,
            b"\x00" * 12,
            RIG[:11],
        ):
            self.assertIsNone(rig_settings.decode_record(bad))

    def test_a_sector_is_blank_a_record_or_invalid(self):
        C = rig_settings.Contents
        self.assertEqual(rig_settings.classify(sector()), (C.BLANK, None))
        self.assertEqual(
            rig_settings.classify(sector(RIG)),
            (C.RECORD, rig_settings.Settings(False, 0)),
        )
        self.assertEqual(rig_settings.classify(sector(b"\x00" * 12)), (C.INVALID, None))


class Backup(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.out = Path(self.dir.name) / "settings-backup"

    def tearDown(self):
        self.dir.cleanup()

    def test_the_backup_reads_the_sector_twice_through_the_uncached_mirror_with_its_sha256(
        self,
    ):
        run = FakeRun(sector(RIG))
        manifest = rig_settings.backup(self.out, run)
        dumps = [ln for ln in run.scripts[0] if ln.startswith("dump binary memory")]
        self.assertEqual(len(dumps), 2, "read twice")
        self.assertLess(
            run.scripts[0].index(probe_load.preflight_jlink()[1]),
            run.scripts[0].index(dumps[0]),
        )
        data = (self.out / "settings.bin").read_bytes()
        self.assertEqual(data, sector(RIG))
        sha = hashlib.sha256(data).hexdigest()
        self.assertEqual(manifest["regions"][0]["sha256"], sha)
        self.assertEqual(
            (self.out / "settings.bin.sha256").read_text(), f"{sha}  settings.bin\n"
        )

    def test_a_blank_sector_is_a_backup_to_keep(self):
        rig_settings.backup(self.out, FakeRun(sector()))
        self.assertEqual((self.out / "settings.bin").read_bytes(), sector())

    def test_a_backup_is_never_overwritten_and_two_reads_that_differ_keep_none(self):
        rig_settings.backup(self.out, FakeRun(sector(RIG)))
        again = FakeRun(sector())
        with self.assertRaisesRegex(rig_flash.RigFlashError, "already holds a backup"):
            rig_settings.backup(self.out, again)
        self.assertEqual(again.scripts, [])
        other = Path(self.dir.name) / "other"
        with self.assertRaisesRegex(rig_flash.LinkError, "differ"):
            rig_settings.backup(other, FakeRun(sector(RIG), second=sector()))
        self.assertFalse(other.exists() and any(other.iterdir()))


class Show(unittest.TestCase):
    def test_show_reads_the_sector_and_decodes_it(self):
        run = FakeRun(sector(RIG))
        text = rig_settings.show(run)
        self.assertIn("dev mode off", text)
        self.assertIn("auto-boot instant", text)
        self.assertIn(RIG.hex(), text)
        self.assertIsNone(run.elfs[0], "nothing loaded")
        self.assertTrue(rig_settings.show(FakeRun(sector())).startswith("blank"))
        self.assertTrue(
            rig_settings.show(FakeRun(sector(b"\x00" * 12))).startswith("invalid")
        )

    def test_pins_that_hold_the_flash_refuse(self):
        def pins(script, elf, rtt, timeout):
            return rig_flash.Session(
                [
                    f"deluge-probe-load: {probe_load.ICEREG_JTTRCSEL:#x} = {probe_load.TRCMUX_SEL:#x}",
                    f"deluge-probe-load: {probe_load.XIP_BASE:#x} = 0xffffffff",
                    probe_load.PINS_CLEARED_MARKER,
                    f"deluge-probe-load: {probe_load.ICEREG_JTTRCSEL:#x} = {probe_load.TRCMUX_SEL:#x}",
                    f"deluge-probe-load: {probe_load.XIP_BASE:#x} = 0xffffffff",
                    probe_load.PREFLIGHT_REFUSED_MARKER,
                ],
                [],
            )

        with self.assertRaisesRegex(rig_flash.RigFlashError, "power-cycle"):
            rig_settings.show(pins)


class Writes(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.estate = Path(self.dir.name)
        self.writer = self.estate / "settings-writer.elf"
        self.writer.write_bytes(b"")

    def tearDown(self):
        self.dir.cleanup()

    def backed_up(self, flash: bytes) -> Path:
        out = self.estate / rig_settings.BACKUP_DIR
        rig_settings.backup(out, FakeRun(flash))
        return out

    def dev_mode(self, run, on=True, reset=False):
        return rig_settings.dev_mode(on, run, self.estate, self.writer, reset)

    def test_dev_mode_needs_a_backup_first(self):
        run = FakeRun(sector(RIG))
        with self.assertRaisesRegex(rig_flash.RigFlashError, "no backup.*backup"):
            self.dev_mode(run)
        self.assertEqual(run.scripts, [], "nothing read, nothing written")
        self.backed_up(sector(RIG))
        (self.estate / rig_settings.BACKUP_DIR / "settings.bin").write_bytes(sector())
        with self.assertRaisesRegex(rig_flash.RigFlashError, "no longer matches"):
            self.dev_mode(run)
        self.assertEqual(run.scripts, [])

    def test_dev_mode_on_goes_through_the_writer_and_is_read_back(self):
        self.backed_up(sector(RIG))
        run = FakeRun(sector(RIG))
        out = self.dev_mode(run, on=True)
        self.assertTrue(out.ok, out.message)
        self.assertEqual(run.flash, sector(record(True, 0)), "auto-boot kept")
        self.assertIn("dev mode on", out.message)
        self.assertIn("auto-boot instant", out.message)
        self.assertEqual(run.elfs, [str(self.writer)])
        s = run.scripts[0]
        sets = {
            int(m[1], 16): (i, int(m[2], 16))
            for i, ln in enumerate(s)
            if (m := SET_RE.match(ln))
        }
        req = rig_settings.REQUEST + rig_flash.MIRROR
        self.assertEqual(sets[req + 4][1], rig_settings.OP_SET_DEV_MODE)
        self.assertEqual(sets[req + 8][1], 1)
        self.assertEqual(sets[req + 12][1], 0, "no reset unless asked")
        self.assertEqual(sets[req][1], rig_settings.REQUEST_MAGIC)
        self.assertGreater(
            sets[req][0],
            max(sets[req + o][0] for o in (4, 8, 12, 0x10, 0x14, 0x18)),
            "magic last",
        )
        self.assertLess(s.index(probe_load.preflight_jlink()[1]), s.index("load"))
        self.assertLess(s.index("load"), sets[req][0])
        dump = next(i for i, ln in enumerate(s) if ln.startswith("dump binary memory"))
        self.assertGreater(
            dump,
            s.index(f"echo {rig_settings.FINISHED_MARKER}\\n"),
            "read back after the answer",
        )
        self.assertNotIn("monitor go", s[dump:], "the board is not reset")

    def test_reset_is_only_on_request(self):
        self.backed_up(sector(RIG))
        run = FakeRun(sector(RIG))
        self.dev_mode(run, reset=True)
        s = run.scripts[0]
        req = rig_settings.REQUEST + rig_flash.MIRROR
        self.assertIn(
            f"set *(unsigned int *){req + 12:#x} = {rig_settings.FLAG_RESET:#x}", s
        )

    def test_a_refusal_names_the_writer_s_code(self):
        self.backed_up(sector(RIG))
        out = self.dev_mode(FakeRun(sector(RIG), refuse=10))
        self.assertFalse(out.ok)
        self.assertIn("code 10", out.message)
        self.assertIn(rig_settings.WRITER_REFUSALS[10], out.message)

    def test_a_read_back_that_disagrees_with_the_request_fails(self):
        self.backed_up(sector(RIG))
        out = self.dev_mode(FakeRun(sector(RIG), stuck=True))
        self.assertFalse(out.ok)
        self.assertIn("dev mode off", out.message)

    def test_the_tool_itself_never_writes_a_flash_address(self):
        self.backed_up(sector(RIG))
        run = FakeRun(sector(RIG))
        self.dev_mode(run)
        for ln in run.scripts[0]:
            for m in re.finditer(
                r"(?:set \*\(unsigned \w+ \*\)|memU\d+ |binary )(0x[0-9a-f]+)", ln
            ):
                addr = int(m[1], 16) & ~rig_flash.MIRROR
                self.assertFalse(0x18000000 <= addr < 0x1C000000, ln)

    def test_a_record_backup_is_restored_through_write_record(self):
        src = self.backed_up(sector(RIG))
        run = FakeRun(sector(record(True, 0)))
        out = rig_settings.restore(src, run, self.writer, reset=False)
        self.assertTrue(out.ok, out.message)
        self.assertEqual(run.flash, sector(RIG))
        self.assertIn("matches the backup", out.message)
        sets = {
            int(m[1], 16): int(m[2], 16)
            for ln in run.scripts[0]
            if (m := SET_RE.match(ln))
        }
        req = rig_settings.REQUEST + rig_flash.MIRROR
        self.assertEqual(sets[req + 4], rig_settings.OP_WRITE_RECORD)
        self.assertEqual(
            b"".join(sets[req + 0x10 + 4 * i].to_bytes(4, "little") for i in range(3)),
            RIG,
        )

    def test_a_blank_backup_is_restored_through_erase(self):
        src = self.backed_up(sector())
        run = FakeRun(sector(record(True, 0)))
        out = rig_settings.restore(src, run, self.writer, reset=False)
        self.assertTrue(out.ok, out.message)
        self.assertEqual(run.flash, sector())
        sets = {
            int(m[1], 16): int(m[2], 16)
            for ln in run.scripts[0]
            if (m := SET_RE.match(ln))
        }
        self.assertEqual(
            sets[rig_settings.REQUEST + rig_flash.MIRROR + 4], rig_settings.OP_ERASE
        )

    def test_a_restore_that_does_not_read_back_as_the_backup_fails(self):
        src = self.backed_up(sector(RIG))
        out = rig_settings.restore(
            src, FakeRun(sector(record(True, 0)), stuck=True), self.writer, reset=False
        )
        self.assertFalse(out.ok)
        self.assertIn("does not match the backup", out.message)

    def test_a_backup_that_is_neither_a_record_nor_blank_is_refused(self):
        for bad in (sector(b"\x00" * 12), sector(RIG + b"\x00")):
            src = Path(tempfile.mkdtemp(dir=self.dir.name)) / "b"
            rig_settings.backup(src, FakeRun(bad))
            run = FakeRun(bad)
            with self.assertRaisesRegex(rig_flash.RigFlashError, "neither"):
                rig_settings.restore(src, run, self.writer, reset=False)
            self.assertEqual(run.scripts, [])

    def test_a_restore_checks_the_backup_s_sha256(self):
        src = self.backed_up(sector(RIG))
        (src / "settings.bin").write_bytes(sector())
        run = FakeRun(sector())
        with self.assertRaisesRegex(rig_flash.RigFlashError, "no longer matches"):
            rig_settings.restore(src, run, self.writer, reset=False)
        self.assertEqual(run.scripts, [])

    def test_no_writer_is_refused_before_the_probe(self):
        self.backed_up(sector(RIG))
        run = FakeRun(sector(RIG))
        with self.assertRaisesRegex(rig_flash.RigFlashError, "settings writer"):
            rig_settings.dev_mode(
                True, run, self.estate, self.estate / "missing", False
            )
        self.assertEqual(run.scripts, [])


@unittest.skipUnless(SDK, "set DELUGE_SDK to compare with the SDK's sources")
class SdkConstants(unittest.TestCase):
    def src(self, rel: str) -> str:
        return (Path(SDK) / rel).read_text()

    def const(self, rel: str, name: str) -> int:
        m = re.search(rf"\b{name}: [\w:<>.]+ = ([^;]+);", self.src(rel))
        self.assertIsNotNone(m, f"{name} in {rel}")
        v = m[1].strip()
        if b := re.fullmatch(r'u32::from_le_bytes\(\*b"(....)"\)', v):
            return int.from_bytes(b[1].encode(), "little")
        if b := re.fullmatch(r"1 << (\d+)", v):
            return 1 << int(b[1])
        return int(v.replace("_", ""), 0)

    def test_the_writer_s_protocol_and_codes(self):
        w = "hw-tests/settings-writer/src/main.rs"
        for name in (
            "REQUEST",
            "RESULT",
            "REQUEST_MAGIC",
            "READY",
            "BUSY",
            "DONE",
            "REFUSED",
            "FLAG_RESET",
        ):
            self.assertEqual(self.const(w, name), getattr(rig_settings, name), name)
        body = re.search(
            r"fn code\(self\) -> u32 \{(.*?)\n    fn reason", self.src(w), re.DOTALL
        )[1]
        codes = {int(c) for c in re.findall(r"=> (\d+),\n", body)}
        self.assertEqual(codes, set(rig_settings.WRITER_REFUSALS))
        ops = "crates/deluge-loader/src/settings.rs"
        for name in ("OP_SET_DEV_MODE", "OP_WRITE_RECORD", "OP_ERASE"):
            self.assertEqual(self.const(ops, name), getattr(rig_settings, name), name)

    def test_the_sector_and_the_record(self):
        self.assertEqual(
            self.const("crates/deluge-bsp/src/flash.rs", "SETTINGS_OFFSET"),
            rig_settings.SETTINGS_OFFSET,
        )
        fmt = self.src("crates/deluge-image/src/settings.rs")
        self.assertIn('pub const MAGIC: [u8; 4] = *b"DSET";', fmt)
        self.assertEqual(
            self.const("crates/deluge-image/src/settings.rs", "VERSION"), 2
        )
        self.assertEqual(
            self.const("crates/deluge-image/src/settings.rs", "DEFAULT_AUTO_BOOT_SECS"),
            5,
        )
        self.assertEqual(
            self.const("crates/deluge-image/src/settings.rs", "MAX_AUTO_BOOT_SECS"), 20
        )


class Lock(unittest.TestCase):
    def test_every_subcommand_runs_under_the_rig_lock_on_the_probe_host(self):
        with tempfile.TemporaryDirectory() as d:
            for argv in (
                ["backup", d],
                ["show"],
                ["dev-mode", "on"],
                ["dev-mode", "off"],
                ["restore", d],
            ):
                with (
                    mock.patch.dict(
                        "os.environ", {"DELUGE_PROBE_HOST": "pi@probe-host"}
                    ),
                    mock.patch.object(
                        rig_lock, "guarded", return_value=rig_lock.EXIT_BUSY
                    ) as g,
                ):
                    self.assertEqual(rig_settings.main(argv), rig_lock.EXIT_BUSY)
                self.assertEqual(g.call_args.args[0], "pi@probe-host")

    def test_no_probe_host_is_a_usage_error(self):
        with (
            mock.patch.dict("os.environ", {}, clear=True),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            self.assertEqual(rig_settings.main(["show"]), rig_settings.EXIT_USAGE)


if __name__ == "__main__":
    unittest.main()
