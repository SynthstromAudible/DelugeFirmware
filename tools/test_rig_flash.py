"""Tests for rig_flash.py: `python3 -m unittest test_rig_flash` (from tools/).

Gate rig-flash:
    the probe flash-writer backs up stage-0's block, both boot slots and the app slot before its first write and
    refuses to write without that backup; it checks the trace pins before it loads anything, loads the slot writer
    into RAM, uploads the .uf2 and writes the request magic last, never writes a flash address itself, reads the
    writer's answer and, after its reset, what booted; a restore puts back the backed-up loader and app through the
    same writer and never stage-0, and refuses a loader restore that would reset unconfirmed. Each region is read twice and kept only when both reads agree; a backup that no
    longer matches its manifest is refused, not replaced. `reset` checks the pins, clears WOVF, pulses nRESET and
    says whether each pending slot confirmed itself. With $DELUGE_SDK set, the SDK constants copied here are
    compared with its sources.
"""

import contextlib
import hashlib
import io
import json
import os
import re
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

import probe_load
import rig_flash
import rig_lock

FLAGS_RE = re.compile(r"^set \*\(unsigned int \*\)(0x[0-9a-f]+) = (0x[0-9a-f]+)$")


def slot_page(body: bytes, sequence: int, confirmed: bool = False) -> bytes:
    """A boot slot's header page (deluge_image::slot's layout) for `body`."""
    head = struct.pack(
        "<IHHIIII",
        rig_flash.SLOT_MAGIC,
        1,
        0,
        sequence,
        len(body),
        zlib.crc32(body),
        0x100,
    )
    head += b"\xff" * (0xF8 - len(head))
    head += struct.pack("<I", zlib.crc32(head))
    head += struct.pack("<I", rig_flash.CONFIRMED if confirmed else 0xFFFFFFFF)
    return head


def slot_bytes(body: bytes, sequence: int, confirmed: bool = False) -> bytes:
    image = slot_page(body, sequence, confirmed) + body
    return image + b"\xff" * (0x70000 - len(image))


def app_bytes(stored: bytes, version: int = 2) -> bytes:
    """An app slot holding a DAPP header of `version` over `stored` (the fields restore reads)."""
    image_len = 0x140 + len(stored)
    head = struct.pack(
        "<IHHIHHI", rig_flash.APP_MAGIC, version, 0, 0x20020000, 1, 1, image_len
    )
    head += b"\xff" * (0x13C - len(head))
    head += struct.pack("<I", zlib.crc32(head))
    image = head + stored
    return image + b"\xff" * (0x2C0000 - len(image))


def uf2_blocks(data: bytes) -> list[tuple[int, int, int, int, int, bytes]]:
    """(flags, target, block_no, num_blocks, family, payload) per block."""
    out = []
    for at in range(0, len(data), 512):
        b = data[at : at + 512]
        m0, m1, flags, target, size, no, num, family = struct.unpack_from("<8I", b)
        assert (m0, m1) == (0x0A324655, 0x9E5D5157)
        assert struct.unpack_from("<I", b, 0x1FC)[0] == 0x0AB16F30
        out.append((flags, target, no, num, family, b[0x20 : 0x20 + size]))
    return out


def reassemble(data: bytes) -> tuple[int, bytes]:
    blocks = uf2_blocks(data)
    image = bytearray()
    for _, target, _, _, _, payload in sorted(blocks, key=lambda b: b[1]):
        assert target == len(image)
        image += payload
    return blocks[0][4], bytes(image)


def reads(pairs: dict[int, int]) -> list[str]:
    return [f"rig-flash: {a:#x} = {v:#x}" for a, v in pairs.items()]


PREFLIGHT_OK = [
    f"deluge-probe-load: {probe_load.ICEREG_JTTRCSEL:#x} = 0x0",
    f"deluge-probe-load: {probe_load.XIP_BASE:#x} = 0xea000006",
]
RESULT = rig_flash.RESULT + rig_flash.MIRROR


def done_reads(state=None, code=0, target=2, offset=0x80000, nbytes=304984, seq=5):
    state = rig_flash.DONE if state is None else state
    return reads(
        {
            RESULT: state,
            RESULT + 4: code,
            RESULT + 8: target,
            RESULT + 12: offset,
            RESULT + 16: nbytes,
            RESULT + 20: seq,
        }
    )


class FakeRun:
    """Stands in for the J-Link session: records each script, keeps each uploaded .uf2, and answers with the
    transcript `answer(script)` gives; a backup script's dumps are written as `flash` holds them."""

    def __init__(
        self,
        answer,
        flash: dict[str, bytes] | None = None,
        second: dict[str, bytes] | None = None,
    ):
        self.answer = answer
        self.flash = flash or {}
        # What a region reads as the second time a script reads it (default: the same).
        self.second = second or {}
        self.scripts: list[list[str]] = []
        self.uploads: list[bytes] = []

    def __call__(self, script, elf, rtt_addr, timeout):
        self.scripts.append(list(script))
        seen: set[str] = set()
        for line in script:
            m = re.match(
                r"^dump binary memory (\S+) (0x[0-9a-f]+) (0x[0-9a-f]+)$", line
            )
            if m:
                start, end = int(m[2], 16), int(m[3], 16)
                region = next(
                    r for r in rig_flash.REGIONS if rig_flash.XIP + r.offset == start
                )
                data = self.flash.get(region.name, b"\x5a" * region.length)
                if region.name in seen:
                    data = self.second.get(region.name, data)
                seen.add(region.name)
                Path(m[1]).write_bytes(data[: end - start])
            m = re.match(r"^restore (\S+) binary (0x[0-9a-f]+)$", line)
            if m:
                self.uploads.append(Path(m[1]).read_bytes())
        return rig_flash.Session(self.answer(script), ["INFO slot-writer starting"])


def ok_answer(script):
    if any(line.startswith("dump binary memory") for line in script):
        return PREFLIGHT_OK
    return [
        *PREFLIGHT_OK,
        rig_flash.REQUESTED_MARKER,
        *done_reads(),
        rig_flash.FINISHED_MARKER,
    ]


class Uf2(unittest.TestCase):
    def test_blocks_carry_256_bytes_at_their_offset_with_the_family(self):
        image = bytes(range(256)) * 3 + b"\x01\x02"
        data = rig_flash.uf2_encode(image, rig_flash.FAMILY_LOADER)
        self.assertEqual(len(data), 4 * 512)
        blocks = uf2_blocks(data)
        self.assertEqual([b[1] for b in blocks], [0, 256, 512, 768])
        self.assertEqual([b[2] for b in blocks], [0, 1, 2, 3])
        self.assertTrue(all(b[0] == 0x2000 and b[3] == 4 for b in blocks))
        self.assertTrue(all(b[4] == 0x51B02BFD for b in blocks))
        self.assertEqual(reassemble(data), (rig_flash.FAMILY_LOADER, image))

    def test_a_file_that_is_not_whole_uf2_blocks_is_refused(self):
        good = rig_flash.uf2_encode(b"\x00" * 300, rig_flash.FAMILY_APP)
        rig_flash.check_uf2(good)
        for bad in (b"", good[:-1], b"\x00" * 512, b"\x00" * (rig_flash.UF2_MAX + 512)):
            with self.assertRaises(rig_flash.RigFlashError):
                rig_flash.check_uf2(bad)


class Slots(unittest.TestCase):
    def test_a_slot_is_valid_only_with_both_crcs(self):
        s = slot_bytes(b"\x11" * 1000, 4, confirmed=True)
        self.assertEqual(rig_flash.parse_slot(s), rig_flash.SlotHeader(4, 1000, True))
        self.assertEqual(rig_flash.slot_image(s), s[: 0x100 + 1000])
        torn_body = bytearray(s)
        torn_body[0x100 + 5] ^= 1
        torn_head = bytearray(s)
        torn_head[0x08] ^= 1
        for bad in (bytes(torn_body), bytes(torn_head), b"\xff" * 0x70000):
            self.assertIsNone(rig_flash.parse_slot(bad))

    def test_the_newest_confirmed_slot_is_kept(self):
        h = rig_flash.SlotHeader
        self.assertEqual(rig_flash.keep_slot(h(3, 9, True), h(4, 9, True)), 1)
        self.assertEqual(rig_flash.keep_slot(h(3, 9, True), h(4, 9, False)), 0)
        self.assertEqual(rig_flash.keep_slot(h(3, 9, False), h(4, 9, False)), 1)
        self.assertEqual(rig_flash.keep_slot(h(4, 9, False), h(4, 9, False)), 0)
        self.assertEqual(rig_flash.keep_slot(None, h(1, 9, False)), 1)
        self.assertIsNone(rig_flash.keep_slot(None, None))

    def test_only_a_v2_app_with_a_good_header_is_taken_from_the_app_slot(self):
        stored = bytes(range(200))
        self.assertEqual(
            rig_flash.app_image(app_bytes(stored)), app_bytes(stored)[: 0x140 + 200]
        )
        self.assertIsNone(rig_flash.app_image(app_bytes(stored, version=1)))
        torn = bytearray(app_bytes(stored))
        torn[0x10] ^= 1
        self.assertIsNone(rig_flash.app_image(bytes(torn)))
        self.assertIsNone(rig_flash.app_image(b"\xff" * 0x2C0000))


class Backup(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.out = Path(self.dir.name) / "flash-backup"

    def tearDown(self):
        self.dir.cleanup()

    def test_the_backup_reads_stage0_both_boot_slots_and_the_app_slot_through_the_flash_window(
        self,
    ):
        run = FakeRun(ok_answer)
        manifest = rig_flash.backup(self.out, run)
        dumps = [ln for ln in run.scripts[0] if ln.startswith("dump binary memory")]
        self.assertEqual(
            [(int(d.split()[4], 16), int(d.split()[5], 16)) for d in dumps],
            [
                (0x18000000, 0x18010000),
                (0x18010000, 0x18080000),
                (0x18080000, 0x180F0000),
                (0x18100000, 0x183C0000),
            ]
            * 2,
            "each region is read twice",
        )
        self.assertLess(
            run.scripts[0].index(probe_load.preflight_jlink()[1]),
            run.scripts[0].index(dumps[0]),
            "the trace pins are checked first",
        )
        names = [r["name"] for r in manifest["regions"]]
        self.assertEqual(names, ["stage0", "slot-a", "slot-b", "app-slot"])
        for r in manifest["regions"]:
            data = (self.out / r["file"]).read_bytes()
            self.assertEqual(r["length"], len(data))
            self.assertEqual(r["sha256"], hashlib.sha256(data).hexdigest())
        self.assertEqual(json.loads((self.out / "manifest.json").read_text()), manifest)
        self.assertEqual(rig_flash.verify_backup(self.out), manifest)
        self.assertEqual(
            sorted(p.name for p in self.out.iterdir()),
            sorted(
                [
                    "manifest.json",
                    *(f"{n}.bin{x}" for n in names for x in ("", ".sha256")),
                ]
            ),
        )
        for r in manifest["regions"]:
            self.assertEqual(
                (self.out / f"{r['file']}.sha256").read_text(),
                f"{r['sha256']}  {r['file']}\n",
                "each region's SHA-256 beside it, as sha256sum -c reads it",
            )

    def test_two_reads_that_differ_leave_no_backup(self):
        flaky = FakeRun(ok_answer, second={"slot-b": b"\x5b" * 0x70000})
        with self.assertRaisesRegex(rig_flash.LinkError, "slot-b.*differ"):
            rig_flash.backup(self.out, flaky)
        self.assertFalse((self.out / "manifest.json").exists())

    def test_a_backup_is_not_taken_over_another_without_force(self):
        first = rig_flash.backup(self.out, FakeRun(ok_answer))
        changed = FakeRun(ok_answer, {"slot-b": b"\x00" * 0x70000})
        with self.assertRaisesRegex(rig_flash.RigFlashError, "already holds a backup"):
            rig_flash.backup(self.out, changed)
        self.assertEqual(changed.scripts, [], "nothing read")
        self.assertEqual(rig_flash.verify_backup(self.out), first)
        failing = FakeRun(ok_answer, {"app-slot": b""})
        with self.assertRaises(rig_flash.RigFlashError):
            rig_flash.backup(self.out, failing, force=True)
        self.assertEqual(
            rig_flash.verify_backup(self.out), first, "a failed --force keeps the old"
        )
        self.assertEqual(
            sorted(p.name for p in self.out.parent.iterdir()), ["flash-backup"]
        )
        again = rig_flash.backup(self.out, changed, force=True)
        self.assertNotEqual(
            again["regions"][2]["sha256"], first["regions"][2]["sha256"]
        )

    def test_against_a_full_flash_image_each_region_must_match_its_slice(self):
        flash = {
            r.name: bytes([i + 1]) * r.length for i, r in enumerate(rig_flash.REGIONS)
        }
        image = bytearray(b"\xff" * 0x400000)
        for r in rig_flash.REGIONS:
            image[r.offset : r.offset + r.length] = flash[r.name]
        full = Path(self.dir.name) / "full.bin"
        full.write_bytes(bytes(image))
        rig_flash.backup(self.out, FakeRun(ok_answer, flash), against=full)
        self.assertTrue((self.out / "manifest.json").exists())
        image[0x80010] ^= 1
        full.write_bytes(bytes(image))
        other = Path(self.dir.name) / "other"
        with self.assertRaisesRegex(rig_flash.RigFlashError, "slot-b.*does not match"):
            rig_flash.backup(other, FakeRun(ok_answer, flash), against=full)
        self.assertFalse((other / "manifest.json").exists())

    def test_a_short_read_or_a_refused_preflight_leaves_no_backup(self):
        short = FakeRun(ok_answer, {"slot-b": b"\x00" * 10})
        with self.assertRaises(rig_flash.RigFlashError):
            rig_flash.backup(self.out, short)
        self.assertFalse((self.out / "manifest.json").exists())
        pins = FakeRun(
            lambda s: [
                f"deluge-probe-load: {probe_load.ICEREG_JTTRCSEL:#x} = {probe_load.TRCMUX_SEL:#x}",
                f"deluge-probe-load: {probe_load.XIP_BASE:#x} = 0xffffffff",
                probe_load.PINS_CLEARED_MARKER,
                f"deluge-probe-load: {probe_load.ICEREG_JTTRCSEL:#x} = {probe_load.TRCMUX_SEL:#x}",
                f"deluge-probe-load: {probe_load.XIP_BASE:#x} = 0xffffffff",
                probe_load.PREFLIGHT_REFUSED_MARKER,
            ]
        )
        with self.assertRaisesRegex(rig_flash.RigFlashError, "power-cycle"):
            rig_flash.backup(self.out, pins)
        self.assertFalse((self.out / "manifest.json").exists())

    def test_a_backup_whose_file_changed_is_not_a_backup(self):
        rig_flash.backup(self.out, FakeRun(ok_answer))
        (self.out / "slot-a.bin").write_bytes(b"\x00" * 0x70000)
        with self.assertRaisesRegex(rig_flash.RigFlashError, "slot-a"):
            rig_flash.verify_backup(self.out)


class Write(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.estate = Path(self.dir.name)
        self.uf2 = self.estate / "loader.uf2"
        self.uf2.write_bytes(
            rig_flash.uf2_encode(b"\x42" * 1000, rig_flash.FAMILY_LOADER)
        )
        self.writer = self.estate / "slot-writer"
        self.writer.write_bytes(b"")

    def tearDown(self):
        self.dir.cleanup()

    def write(self, run, reset=True, confirm=False):
        return rig_flash.write(
            self.uf2, run, self.estate, self.writer, reset=reset, confirm=confirm
        )

    def test_the_first_write_backs_up_first_and_a_failed_backup_writes_nothing(self):
        run = FakeRun(ok_answer)
        with contextlib.redirect_stderr(io.StringIO()) as err:
            self.write(run)
        self.assertIn("backing up the flash first", err.getvalue())
        self.assertEqual(len(run.scripts), 2)
        self.assertTrue(
            any(ln.startswith("dump binary memory") for ln in run.scripts[0])
        )
        self.assertTrue((self.estate / "flash-backup" / "manifest.json").exists())
        again = FakeRun(ok_answer)
        self.write(again)
        self.assertEqual(len(again.scripts), 1, "a backup exists: none taken again")

        fresh = tempfile.TemporaryDirectory()
        self.addCleanup(fresh.cleanup)
        failing = FakeRun(ok_answer, {"app-slot": b""})
        with (
            self.assertRaises(rig_flash.RigFlashError),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            rig_flash.write(
                self.uf2,
                failing,
                Path(fresh.name),
                self.writer,
                reset=True,
                confirm=False,
            )
        self.assertEqual(len(failing.scripts), 1, "only the backup ran")
        self.assertEqual(failing.uploads, [])

    def test_a_backup_that_no_longer_checks_out_is_refused_not_replaced(self):
        kept = self.estate / "flash-backup"
        rig_flash.backup(kept, FakeRun(ok_answer))
        (kept / "slot-a.bin").write_bytes(b"\x00" * 0x70000)
        before = {p.name: p.read_bytes() for p in kept.iterdir()}
        run = FakeRun(ok_answer)
        with self.assertRaisesRegex(rig_flash.RigFlashError, "slot-a.*not replaced"):
            self.write(run)
        self.assertEqual(run.scripts, [], "nothing read, nothing written")
        self.assertEqual({p.name: p.read_bytes() for p in kept.iterdir()}, before)

    def test_a_file_where_the_backup_dir_goes_is_refused(self):
        (self.estate / "flash-backup").write_text("")
        run = FakeRun(ok_answer)
        with self.assertRaisesRegex(rig_flash.RigFlashError, "not a directory"):
            self.write(run)
        self.assertEqual(run.scripts, [])

    def test_an_empty_backup_dir_is_backed_up_into(self):
        (self.estate / "flash-backup").mkdir()
        run = FakeRun(ok_answer)
        with contextlib.redirect_stderr(io.StringIO()):
            self.write(run)
        self.assertEqual(len(run.scripts), 2)
        rig_flash.verify_backup(self.estate / "flash-backup")

    def test_the_result_word_is_cleared_after_the_load_and_before_the_writer_runs(self):
        rig_flash.backup(self.estate / "flash-backup", FakeRun(ok_answer))
        run = FakeRun(ok_answer)
        self.write(run)
        s = run.scripts[0]
        clear = f"set *(unsigned int *){rig_flash.RESULT + rig_flash.MIRROR:#x} = 0x0"
        self.assertLess(s.index("load"), s.index(clear))
        self.assertLess(s.index(clear), s.index("monitor go"))

    def test_the_script_checks_the_pins_loads_into_ram_uploads_and_writes_the_magic_last(
        self,
    ):
        rig_flash.backup(self.estate / "flash-backup", FakeRun(ok_answer))
        run = FakeRun(ok_answer)
        self.write(run, reset=True, confirm=True)
        s = run.scripts[0]
        at = s.index
        self.assertLess(at(probe_load.preflight_jlink()[1]), at("load"))
        self.assertLess(at("monitor reset"), at("load"))
        upload = next(ln for ln in s if ln.startswith("restore "))
        self.assertTrue(
            upload.endswith(f"binary {rig_flash.UF2_BUF + rig_flash.MIRROR:#x}")
        )
        self.assertEqual(run.uploads, [self.uf2.read_bytes()])
        sets = {
            int(m[1], 16): (i, int(m[2], 16))
            for i, ln in enumerate(s)
            if (m := FLAGS_RE.match(ln))
        }
        req = rig_flash.REQUEST + rig_flash.MIRROR
        data = self.uf2.read_bytes()
        self.assertEqual(sets[req + 4][1], len(data))
        self.assertEqual(sets[req + 8][1], zlib.crc32(data))
        self.assertEqual(
            sets[req + 12][1], rig_flash.FLAG_RESET | rig_flash.FLAG_CONFIRM
        )
        self.assertEqual(sets[req][1], rig_flash.REQUEST_MAGIC)
        self.assertGreater(sets[req][0], max(sets[req + o][0] for o in (4, 8, 12)))
        self.assertGreater(sets[req][0], at(upload))
        self.assertLess(at("load"), at(upload))

    def test_the_tool_itself_never_writes_a_flash_address(self):
        rig_flash.backup(self.estate / "flash-backup", FakeRun(ok_answer))
        run = FakeRun(ok_answer)
        self.write(run)
        for ln in run.scripts[0]:
            for m in re.finditer(
                r"(?:set \*\(unsigned \w+ \*\)|memU\d+ |binary )(0x[0-9a-f]+)", ln
            ):
                addr = int(m[1], 16) & ~rig_flash.MIRROR
                self.assertFalse(0x18000000 <= addr < 0x1C000000, ln)

    def test_without_reset_nothing_after_the_answer_runs_the_core(self):
        rig_flash.backup(self.estate / "flash-backup", FakeRun(ok_answer))
        run = FakeRun(ok_answer)
        self.write(run, reset=False)
        s = run.scripts[0]
        tail = s[s.index(f"echo {rig_flash.FINISHED_MARKER}\\n") :]
        self.assertNotIn("monitor go", tail)
        self.assertIn("detach", tail)

    def test_a_written_loader_and_what_booted_are_reported(self):
        rig_flash.backup(self.estate / "flash-backup", FakeRun(ok_answer))
        x = rig_flash.MIRROR + rig_flash.XIP
        booted = [
            *PREFLIGHT_OK,
            rig_flash.REQUESTED_MARKER,
            *done_reads(),
            rig_flash.FINISHED_MARKER,
            rig_flash.BOOTED_MARKER,
            "rig-flash: pc = 0x200359a4",
            "rig-flash: cpsr = 0x6000001f",
            *reads(
                {
                    probe_load.MAILBOX + probe_load.MIRROR: 0,
                    rig_flash.BOOT_INFO + rig_flash.MIRROR: 0x53300003,
                    x + 0x10000: rig_flash.SLOT_MAGIC,
                    x + 0x10008: 4,
                    x + 0x100FC: rig_flash.CONFIRMED,
                    x + 0x80000: rig_flash.SLOT_MAGIC,
                    x + 0x80008: 5,
                    x + 0x800FC: 0xFFFFFFFF,
                    x + 0x100000: rig_flash.APP_MAGIC,
                }
            ),
        ]
        out = self.write(FakeRun(lambda s: booted))
        self.assertTrue(out.ok)
        self.assertEqual(
            (out.target, out.slot, out.offset, out.nbytes, out.sequence),
            ("loader", "B", 0x80000, 304984, 5),
        )
        self.assertIn("0x200359a4", out.boot)
        self.assertIn("SYS", out.boot)
        self.assertIn("slot B seq 5 pending", out.boot)
        self.assertIn("rig_flash.py reset", out.boot)
        self.assertIn("slot A seq 4 confirmed", out.boot)
        self.assertIn("stage-0 entered slot A: rolled back", out.boot)

    def test_a_refusal_names_the_writer_s_code(self):
        rig_flash.backup(self.estate / "flash-backup", FakeRun(ok_answer))
        refused = [
            *PREFLIGHT_OK,
            rig_flash.REQUESTED_MARKER,
            *done_reads(
                state=rig_flash.REFUSED, code=11, target=0, offset=0, nbytes=0, seq=0
            ),
            rig_flash.FINISHED_MARKER,
        ]
        out = self.write(FakeRun(lambda s: refused), reset=False)
        self.assertFalse(out.ok)
        self.assertEqual(out.code, 11)
        self.assertIn("does not check out", out.message)

    def test_link_failures_say_where_the_session_stopped(self):
        rig_flash.backup(self.estate / "flash-backup", FakeRun(ok_answer))
        never_ready = [
            *PREFLIGHT_OK,
            rig_flash.NEVER_READY_MARKER,
            "rig-flash: pc = 0xffff007c",
            "rig-flash: cpsr = 0x1db",
        ]
        with self.assertRaisesRegex(
            rig_flash.LinkError, "never said it was ready.*0xffff007c.*UND"
        ):
            self.write(FakeRun(lambda s: never_ready))
        never_done = [
            *PREFLIGHT_OK,
            rig_flash.REQUESTED_MARKER,
            *done_reads(state=rig_flash.BUSY),
            rig_flash.NEVER_DONE_MARKER,
        ]
        with self.assertRaisesRegex(rig_flash.LinkError, "never finished"):
            self.write(FakeRun(lambda s: never_done))
        cut = [*PREFLIGHT_OK, "Remote connection closed"]
        with self.assertRaisesRegex(rig_flash.LinkError, "Remote connection closed"):
            self.write(FakeRun(lambda s: cut))

    def test_pins_that_hold_the_flash_stop_the_write_before_any_load(self):
        rig_flash.backup(self.estate / "flash-backup", FakeRun(ok_answer))
        pins = [
            f"deluge-probe-load: {probe_load.ICEREG_JTTRCSEL:#x} = 0x0",
            f"deluge-probe-load: {probe_load.XIP_BASE:#x} = 0xffffffff",
            probe_load.PREFLIGHT_REFUSED_MARKER,
        ]
        with self.assertRaisesRegex(rig_flash.RigFlashError, "0xFF"):
            self.write(FakeRun(lambda s: pins))

    def test_a_malformed_uf2_is_refused_before_the_probe(self):
        rig_flash.backup(self.estate / "flash-backup", FakeRun(ok_answer))
        self.uf2.write_bytes(b"\x00" * 100)
        run = FakeRun(ok_answer)
        with self.assertRaises(rig_flash.RigFlashError):
            self.write(run)
        self.assertEqual(run.scripts, [])


class Restore(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.estate = Path(self.dir.name)
        self.writer = self.estate / "slot-writer"
        self.writer.write_bytes(b"")
        self.stage0 = bytes((i * 31) & 0xFF for i in range(0x10000))
        self.old_loader = bytes((i * 7) & 0xFF for i in range(5000))
        self.app = bytes((i * 3) & 0xFF for i in range(9000))
        self.flash = {
            "stage0": self.stage0,
            "slot-a": slot_bytes(self.old_loader, 3, confirmed=True),
            "slot-b": slot_bytes(b"\x99" * 64, 4, confirmed=False),
            "app-slot": app_bytes(self.app),
        }
        self.src = self.estate / "flash-backup"
        rig_flash.backup(self.src, FakeRun(ok_answer, self.flash))

    def tearDown(self):
        self.dir.cleanup()

    def test_the_kept_loader_and_the_app_go_back_through_the_writer_and_stage0_never(
        self,
    ):
        run = FakeRun(ok_answer)
        outs = rig_flash.restore(
            self.src, run, self.estate, self.writer, reset=True, confirm=True
        )
        self.assertEqual(len(outs), 2)
        (fam_l, loader), (fam_a, app) = (reassemble(u) for u in run.uploads)
        self.assertEqual(fam_l, rig_flash.FAMILY_LOADER)
        self.assertEqual(loader, self.flash["slot-a"][: 0x100 + len(self.old_loader)])
        self.assertEqual(fam_a, rig_flash.FAMILY_APP)
        self.assertEqual(app, self.flash["app-slot"][: 0x140 + len(self.app)])
        for u in run.uploads:
            self.assertNotIn(self.stage0[:4096], reassemble(u)[1])
        flags = [
            int(FLAGS_RE.match(ln)[2], 16)
            for s in run.scripts
            for ln in s
            if FLAGS_RE.match(ln)
            and int(FLAGS_RE.match(ln)[1], 16)
            == rig_flash.REQUEST + rig_flash.MIRROR + 12
        ]
        self.assertEqual(
            flags,
            [rig_flash.FLAG_CONFIRM, rig_flash.FLAG_CONFIRM | rig_flash.FLAG_RESET],
            "only the last write resets",
        )

    def test_a_loader_restore_that_would_reset_unconfirmed_is_refused_before_the_probe(
        self,
    ):
        # The writer's watchdog reset reads to stage-0 as a killed boot: the restored loader, pending, would be
        # rolled back from at once.
        run = FakeRun(ok_answer)
        with self.assertRaises(rig_flash.RigFlashError) as caught:
            rig_flash.restore(
                self.src, run, self.estate, self.writer, reset=True, confirm=False
            )
        self.assertIn("--confirm-loader", str(caught.exception))
        self.assertIn("--no-reset", str(caught.exception))
        self.assertIn("rig_flash.py reset", str(caught.exception))
        self.assertEqual(run.scripts, [])

    def test_a_loader_restore_without_the_reset_needs_no_confirm(self):
        run = FakeRun(ok_answer)
        outs = rig_flash.restore(
            self.src, run, self.estate, self.writer, reset=False, confirm=False
        )
        self.assertEqual(len(outs), 2)
        self.assertTrue(all(o.ok for o in outs))

    def test_the_cli_refuses_it_with_the_tool_s_exit_code(self):
        with (
            mock.patch.object(
                rig_flash, "JLinkRunner", return_value=FakeRun(ok_answer)
            ),
            contextlib.redirect_stderr(io.StringIO()) as err,
        ):
            args = rig_flash.build_parser().parse_args(
                [
                    "restore",
                    str(self.src),
                    "--writer",
                    str(self.writer),
                    "--estate",
                    str(self.estate),
                ]
            )
            args.host = "probe-host"
            self.assertEqual(rig_flash.run(args), rig_flash.EXIT_TOOL)
        self.assertIn("--confirm-loader", err.getvalue())

    def test_an_app_slot_the_writer_cannot_take_is_skipped_and_said(self):
        self.flash["app-slot"] = app_bytes(self.app, version=1)
        src = self.estate / "v1-backup"
        rig_flash.backup(src, FakeRun(ok_answer, self.flash))
        run = FakeRun(ok_answer)
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            outs = rig_flash.restore(
                src, run, self.estate, self.writer, reset=True, confirm=True
            )
        self.assertEqual(len(outs), 1)
        self.assertEqual(reassemble(run.uploads[0])[0], rig_flash.FAMILY_LOADER)
        self.assertIn("app slot", err.getvalue())


def slot_reads(a: tuple[int, int], b: tuple[int, int], boot_info: int = 0) -> list[str]:
    """The reads of both boot slots' magic, sequence and confirm word, and the boot-info word."""
    x = rig_flash.MIRROR + rig_flash.XIP
    words = {rig_flash.BOOT_INFO + rig_flash.MIRROR: boot_info}
    for off, (seq, confirm) in ((0x10000, a), (0x80000, b)):
        words |= {
            x + off: rig_flash.SLOT_MAGIC,
            x + off + 8: seq,
            x + off + 0xFC: confirm,
        }
    return reads(words)


PENDING = 0xFFFFFFFF


class Reset(unittest.TestCase):
    def reset(self, before, after, pulse=None):
        sessions = iter([before, after])
        run = FakeRun(lambda s: next(sessions))
        pulses = []
        out = rig_flash.reset(
            run, pulse or (lambda: pulses.append(1)), sleep=lambda s: None
        )
        return run, pulses, out

    BEFORE = (
        *PREFLIGHT_OK,
        rig_flash.BEFORE_MARKER,
        *slot_reads((4, rig_flash.CONFIRMED), (5, PENDING)),
        *reads({rig_flash.WRCSR: 0x1F}),
        rig_flash.WOVF_CLEARED_MARKER,
    )

    def no_pulse(self, before, why):
        pulses = []
        with self.assertRaisesRegex(rig_flash.LinkError, why):
            self.reset(before, [], pulse=lambda: pulses.append(1))
        self.assertEqual(pulses, [])

    def test_a_session_that_stops_before_wovf_is_cleared_pulses_nothing(self):
        cut = self.BEFORE[: self.BEFORE.index(rig_flash.BEFORE_MARKER) + 1]
        self.no_pulse(cut, "WOVF")

    def test_wovf_still_set_after_the_clear_pulses_nothing(self):
        before = [
            *self.BEFORE[:-2],
            *reads({rig_flash.WRCSR: 0x9F}),
            rig_flash.WOVF_CLEARED_MARKER,
        ]
        self.no_pulse(before, "WOVF.*0x9f")

    def test_a_timed_out_session_is_a_link_error(self):
        self.no_pulse([*self.BEFORE, rig_flash.TIMED_OUT_MARKER], "timed out")
        sessions = iter(
            [self.BEFORE, [rig_flash.BOOTED_MARKER, rig_flash.TIMED_OUT_MARKER]]
        )
        with self.assertRaisesRegex(rig_flash.LinkError, "timed out"):
            rig_flash.reset(
                FakeRun(lambda s: next(sessions)), lambda: None, sleep=lambda s: None
            )

    def test_wovf_is_read_back_after_the_clear(self):
        s = rig_flash.reset_commands()
        clear = f"monitor memU16 {rig_flash.WRCSR:#x} = 0xa500"
        back = next(i for i, ln in enumerate(s) if "unsigned short" in ln)
        self.assertLess(s.index(clear), back)
        self.assertLess(back, s.index(f"echo {rig_flash.WOVF_CLEARED_MARKER}\\n"))

    def test_the_pins_are_checked_wovf_cleared_then_nreset_pulsed_then_the_boot_read(
        self,
    ):
        after = [
            rig_flash.BOOTED_MARKER,
            "rig-flash: pc = 0x200359a4",
            "rig-flash: cpsr = 0x6000001f",
            *slot_reads((4, rig_flash.CONFIRMED), (5, rig_flash.CONFIRMED), 0x53300102),
        ]
        run, pulses, out = self.reset(self.BEFORE, after)
        first, second = run.scripts
        clear = f"monitor memU16 {rig_flash.WRCSR:#x} = 0xa500"
        self.assertLess(
            first.index(probe_load.preflight_jlink()[1]), first.index(clear)
        )
        self.assertEqual(pulses, [1])
        for s in run.scripts:
            self.assertNotIn("load", s)
            self.assertNotIn("monitor reset", s)
        self.assertIn("monitor halt", second)
        self.assertIn("stage-0 entered slot B: its pending try", out)
        self.assertIn("Slot B was pending and is confirmed now", out)

    def test_a_pending_slot_still_pending_after_the_reset_is_said(self):
        after = [
            rig_flash.BOOTED_MARKER,
            "rig-flash: pc = 0x200359a4",
            "rig-flash: cpsr = 0x6000001f",
            *slot_reads((4, rig_flash.CONFIRMED), (5, PENDING)),
        ]
        _, _, out = self.reset(self.BEFORE, after)
        self.assertIn("Slot B is still pending", out)
        self.assertIn("boot-info word is 0", out)

    def test_pins_that_hold_the_flash_stop_the_reset_before_the_pulse(self):
        pins = [
            f"deluge-probe-load: {probe_load.ICEREG_JTTRCSEL:#x} = 0x0",
            f"deluge-probe-load: {probe_load.XIP_BASE:#x} = 0xffffffff",
            probe_load.PREFLIGHT_REFUSED_MARKER,
        ]
        pulses = []
        with self.assertRaisesRegex(rig_flash.RigFlashError, "0xFF"):
            self.reset(pins, [], pulse=lambda: pulses.append(1))
        self.assertEqual(pulses, [], "no pulse after a refusal")

    def test_a_pulse_that_fails_is_a_link_error(self):
        def fail():
            raise rig_flash.LinkError("JLinkExe could not pulse nRESET")

        with self.assertRaisesRegex(rig_flash.LinkError, "nRESET"):
            self.reset(self.BEFORE, [], pulse=fail)

    def test_the_pulse_is_nreset_low_then_high_without_connecting(self):
        self.assertEqual(
            rig_flash.pulse_commands(), ["r0", "sleep 100", "r1", "st", "qc"]
        )

    def test_a_failed_pulse_lets_nreset_go_and_says_so(self):
        calls = []

        def fake(argv, **kw):
            calls.append((Path(argv[argv.index("-CommandFile") + 1]).read_text(), kw))
            code = 1 if len(calls) == 1 else 0
            return subprocess.CompletedProcess(argv, code, "VTarget=3.3V RESET=1\n", "")

        with (
            mock.patch.object(rig_flash.subprocess, "run", side_effect=fake),
            self.assertRaisesRegex(
                rig_flash.LinkError, "could not pulse.*released.*RESET=1"
            ),
        ):
            rig_flash.JLinkPulse("pi@probe-host", "/bin/true")()
        self.assertEqual(
            [c[0].splitlines() for c in calls],
            [rig_flash.pulse_commands(), ["r1", "st", "qc"]],
        )
        self.assertTrue(all(c[1]["stdin"] is subprocess.DEVNULL for c in calls))


class WdtReset(unittest.TestCase):
    def test_the_probe_resets_through_the_watchdog_after_the_pins_and_reads_what_booted(
        self,
    ):
        after = [
            *PREFLIGHT_OK,
            rig_flash.BOOTED_MARKER,
            "rig-flash: pc = 0x200359a4",
            "rig-flash: cpsr = 0x6000001f",
            *slot_reads((4, rig_flash.CONFIRMED), (5, PENDING)),
        ]
        run = FakeRun(lambda s: after)
        out = rig_flash.wdt_reset(run)
        (s,) = run.scripts
        writes = [ln for ln in s if ln.startswith("monitor memU16 0xfcfe")]
        self.assertEqual(
            writes,
            [
                "monitor memU16 0xfcfe0004 = 0xa500",
                "monitor memU16 0xfcfe0000 = 0xa558",
                "monitor memU16 0xfcfe0002 = 0x5a00",
                "monitor memU16 0xfcfe0004 = 0x5a40",
                "monitor memU16 0xfcfe0000 = 0xa578",
            ],
        )
        self.assertLess(s.index(probe_load.preflight_jlink()[1]), s.index(writes[0]))
        self.assertIn("slot B seq 5 pending", out)

    def test_pins_that_hold_the_flash_refuse(self):
        pins = [
            f"deluge-probe-load: {probe_load.ICEREG_JTTRCSEL:#x} = 0x0",
            f"deluge-probe-load: {probe_load.XIP_BASE:#x} = 0xffffffff",
            probe_load.PREFLIGHT_REFUSED_MARKER,
        ]
        with self.assertRaisesRegex(rig_flash.RigFlashError, "0xFF"):
            rig_flash.wdt_reset(FakeRun(lambda s: pins))


SDK = os.environ.get("DELUGE_SDK")


@unittest.skipUnless(SDK, "set $DELUGE_SDK to a deluge-sdk checkout to compare")
class SdkConstants(unittest.TestCase):
    """The Python copies of the SDK's constants match its sources."""

    def src(self, rel: str) -> str:
        return (Path(SDK) / rel).read_text()

    def const(self, rel: str, name: str) -> int:
        m = re.search(rf"\b{name}: \w+ = ([^;]+);", self.src(rel))
        self.assertIsNotNone(m, f"{name} in {rel}")
        v = m[1].strip()
        if b := re.fullmatch(r'u32::from_le_bytes\(\*b"(....)"\)', v):
            return int.from_bytes(b[1].encode(), "little")
        if b := re.fullmatch(r"1 << (\d+)", v):
            return 1 << int(b[1])
        return int(v.replace("_", ""), 0)

    def test_the_image_formats(self):
        uf2, slot, app = (
            "crates/deluge-image/src/uf2.rs",
            "crates/deluge-image/src/slot.rs",
            "crates/deluge-image/src/app.rs",
        )
        self.assertEqual(self.const(uf2, "MAX_BLOCKS") * 512, rig_flash.UF2_MAX)
        self.assertEqual(self.const(uf2, "MAGIC_START0"), rig_flash.UF2_START0)
        self.assertEqual(self.const(uf2, "MAGIC_START1"), rig_flash.UF2_START1)
        self.assertEqual(self.const(uf2, "MAGIC_END"), rig_flash.UF2_END)
        oled = re.search(
            r"DELUGE_OLED: Families = Families \{\s*app: (\w+),\s*loader: (\w+),",
            self.src(uf2),
        )
        self.assertEqual(
            (int(oled[1].replace("_", ""), 0), int(oled[2].replace("_", ""), 0)),
            (rig_flash.FAMILY_APP, rig_flash.FAMILY_LOADER),
        )
        self.assertEqual(self.const(slot, "MAGIC"), rig_flash.SLOT_MAGIC)
        self.assertEqual(self.const(slot, "CONFIRMED"), rig_flash.CONFIRMED)
        self.assertEqual(self.const(slot, "SLOT_LEN"), rig_flash.SLOT_LEN)
        self.assertEqual(
            (self.const(slot, "SLOT_A_OFFSET"), self.const(slot, "SLOT_B_OFFSET")),
            tuple(o for _, o in rig_flash.BOOT_SLOTS),
        )
        self.assertEqual(self.const(slot, "BOOT_INFO_ADDR"), rig_flash.BOOT_INFO)
        self.assertEqual(self.const(slot, "BOOT_INFO_TAG"), rig_flash.BOOT_INFO_TAG)
        reasons = re.search(r"pub enum Reason \{(.*?)\n\}", self.src(slot), re.DOTALL)[
            1
        ]
        self.assertEqual(
            {int(v): n for n, v in re.findall(r"(\w+) = (\d+),", reasons)},
            {k: v[0] for k, v in rig_flash.BOOT_REASONS.items()},
        )
        self.assertEqual(self.const(app, "APP_MAGIC"), rig_flash.APP_MAGIC)
        self.assertEqual(self.const(app, "APP_HEADER_LEN"), rig_flash.APP_HEADER)
        self.assertEqual(self.const(app, "APP_SLOT_LEN"), rig_flash.APP_SLOT_LEN)
        bsp = "crates/deluge-bsp/src/flash.rs"
        self.assertEqual(self.const(bsp, "SLOT_OFFSET"), rig_flash.APP_SLOT)
        self.assertEqual(self.const(bsp, "SLOT_LEN"), rig_flash.APP_SLOT_LEN)

    def test_the_slot_writer_s_protocol_and_codes(self):
        w = "hw-tests/slot-writer/src/main.rs"
        for name in (
            "REQUEST",
            "RESULT",
            "REQUEST_MAGIC",
            "READY",
            "BUSY",
            "DONE",
            "REFUSED",
            "FLAG_RESET",
            "FLAG_CONFIRM",
            "UF2_BUF",
        ):
            self.assertEqual(self.const(w, name), getattr(rig_flash, name), name)
        codes = {int(c) for c in re.findall(r"=> (\d+),\n", self.src(w))}
        self.assertEqual(codes, set(rig_flash.WRITER_REFUSALS))
        self.assertFalse(codes & set(rig_flash.WRITER_RESERVED))


class Lock(unittest.TestCase):
    def test_every_subcommand_runs_under_the_rig_lock_on_the_probe_host(self):
        with tempfile.TemporaryDirectory() as d:
            uf2 = Path(d) / "x.uf2"
            uf2.write_bytes(rig_flash.uf2_encode(b"\x00" * 10, rig_flash.FAMILY_APP))
            for argv in (
                ["backup", d],
                ["write", str(uf2)],
                ["restore", d],
                ["reset"],
                ["wdt-reset"],
            ):
                with (
                    mock.patch.dict(
                        "os.environ", {"DELUGE_PROBE_HOST": "pi@probe-host"}
                    ),
                    mock.patch.object(
                        rig_lock, "guarded", return_value=rig_lock.EXIT_BUSY
                    ) as g,
                ):
                    self.assertEqual(rig_flash.main(argv), rig_lock.EXIT_BUSY)
                self.assertEqual(g.call_args.args[0], "pi@probe-host")

    def test_no_probe_host_is_a_usage_error(self):
        with (
            mock.patch.dict("os.environ", {}, clear=True),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            self.assertEqual(
                rig_flash.main(["backup", "/nonexistent"]), rig_flash.EXIT_USAGE
            )


if __name__ == "__main__":
    unittest.main()
