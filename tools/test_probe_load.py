"""Tests for probe_load.py: `python3 -m unittest test_probe_load` (from tools/).

Gate probe-load:
    a probe load holds the loader before it writes anything, writes SDRAM segments where they run and SRAM ones into
    the loader's staging window through the uncached mirror, and writes the launch request (the bytes the loader
    checks, deluge_image::probe) last; before the reset it checks that the trace pins do not hold the SPI flash, and
    when the loader never holds it says why
"""

import struct
import tempfile
import unittest
from dataclasses import dataclass
from pathlib import Path

import probe_load


@dataclass
class Seg:
    paddr: int
    vaddr: int
    flags: int
    data: bytes


class FakeElf:
    def __init__(self, entry, segs):
        self.entry = entry
        self._segs = segs

    def segments(self):
        return self._segs


SRAM_CODE = Seg(0x20092060, 0x20092060, 5, b"\x00" * 16)
SDRAM_DATA = Seg(0x0C100000, 0x0C100000, 6, b"\x11" * 64)


class PlanTests(unittest.TestCase):
    def test_the_launch_request_is_the_sdk_s_golden_vector(self):
        p = probe_load.plan(FakeElf(0x20092060, [SRAM_CODE]))
        self.assertEqual(
            p.launch_request().hex(),
            "504c4348a758a11560200920010000006020d90f602009201000000000000000",
        )

    def test_sram_is_staged_and_sdram_is_written_in_place(self):
        p = probe_load.plan(FakeElf(0x20092060, [SRAM_CODE, SDRAM_DATA]))
        self.assertEqual([w.addr for w in p.writes], [0x0FD92060, 0x0C100000])
        self.assertEqual([w.mirror for w in p.writes], [0x4FD92060, 0x4C100000])
        self.assertEqual(p.descs[1], probe_load.Desc(0x0C100000, 0x0C100000, 64))

    def test_retention_ram_is_skipped_and_elsewhere_is_refused(self):
        p = probe_load.plan(
            FakeElf(0x20092060, [SRAM_CODE, Seg(0x20001000, 0, 6, b"x")])
        )
        self.assertEqual(len(p.descs), 1)
        with self.assertRaises(probe_load.PlanError):
            probe_load.plan(
                FakeElf(0x20092060, [SRAM_CODE, Seg(0x0FD20000, 0, 6, b"x")])
            )

    def test_a_paint_is_a_staged_write_of_its_word(self):
        paint = probe_load.parse_paint("0x20200000:16:0x57ACC0DE")
        p = probe_load.plan(FakeElf(0x20092060, [SRAM_CODE]), [paint])
        self.assertEqual(p.writes[-1].data, struct.pack("<I", 0x57ACC0DE) * 4)
        self.assertEqual(p.descs[-1], probe_load.Desc(0x0FF00000, 0x20200000, 16))


class JLinkTests(unittest.TestCase):
    def commands(self):
        p = probe_load.plan(FakeElf(0x20092060, [SRAM_CODE, SDRAM_DATA]))
        files = Path(tempfile.mkdtemp())
        return p, files, probe_load.jlink_commands(p, files)

    def test_the_hold_is_requested_before_the_reset_and_awaited_before_any_write(self):
        _, _, cmds = self.commands()
        hold = cmds.index(
            f"set *(unsigned int *)0x6000f000 = {probe_load.HOLD_REQUEST:#x}"
        )
        reset = cmds.index("monitor memU16 0xfcfe0000 = 0xa578")
        wait = next(
            i
            for i, c in enumerate(cmds)
            if c.startswith("while ") and "0x444c484c" in c
        )
        first_write = next(i for i, c in enumerate(cmds) if c.startswith("restore "))
        self.assertLess(hold, reset)
        self.assertLess(reset, wait)
        self.assertLess(wait, first_write)

    def test_segments_go_through_the_mirror_and_the_launch_word_is_last(self):
        p, files, cmds = self.commands()
        restores = [c for c in cmds if c.startswith("restore ")]
        self.assertEqual(restores[0], f"restore {files / 'seg0.bin'} binary 0x4fd92060")
        self.assertEqual(
            restores[-1], f"restore {files / 'mailbox.bin'} binary 0x6000f004"
        )
        self.assertEqual((files / "mailbox.bin").read_bytes(), p.launch_body())
        launch = cmds.index(
            f"set *(unsigned int *)0x6000f000 = {probe_load.LAUNCH_REQUEST:#x}"
        )
        self.assertGreater(launch, cmds.index(restores[-1]))
        self.assertNotIn("load", cmds)


class ProbeRsTests(unittest.TestCase):
    def test_the_hold_writes_come_first_and_the_launch_word_last(self):
        p = probe_load.plan(FakeElf(0x20092060, [SRAM_CODE]))
        before, after = probe_load.probe_rs_steps(
            p, Path(tempfile.mkdtemp()), ["probe-rs", "--chip", "R7S721020"]
        )
        self.assertEqual(before[0][:2], ["probe-rs", "write"])
        self.assertIn("0x444c4850", before[1])
        self.assertEqual(after[-1][-2:], ["0x6000f000", "0x48434c50"])
        self.assertTrue(any("download" in c for c in after))


FLASH_FF = 0xFFFFFFFF
VECTOR = 0xEA000010  # a branch: a flash that holds a program


class PreflightTests(unittest.TestCase):
    def test_a_readable_flash_with_the_mux_clear_goes(self):
        self.assertIs(probe_load.preflight(0, VECTOR).action, probe_load.Action.GO)

    def test_a_set_mux_is_cleared_and_rechecked_whatever_the_flash_reads(self):
        for vector in (VECTOR, FLASH_FF):
            r = probe_load.preflight(probe_load.TRCMUX_SEL, vector)
            self.assertIs(r.action, probe_load.Action.CLEAR)

    def test_a_flash_still_ff_after_the_clear_names_the_trace_pins_and_a_power_cycle(
        self,
    ):
        r = probe_load.preflight(0, FLASH_FF, cleared=True)
        self.assertIs(r.action, probe_load.Action.REFUSE)
        self.assertEqual(
            r.message,
            "trace pins hold the SPI flash (ICEREG JTTRCSEL.TRCMUX_SEL): power-cycle the Deluge, then load again",
        )

    def test_a_mux_that_stays_set_after_the_clear_is_refused_the_same_way(self):
        r = probe_load.preflight(probe_load.TRCMUX_SEL, VECTOR, cleared=True)
        self.assertIs(r.action, probe_load.Action.REFUSE)
        self.assertIn("power-cycle", r.message)

    def test_a_flash_that_reads_ff_with_the_mux_clear_and_untouched_is_blank_or_unreadable(
        self,
    ):
        r = probe_load.preflight(0, FLASH_FF)
        self.assertIs(r.action, probe_load.Action.REFUSE)
        self.assertIn("blank or unreadable", r.message)
        self.assertNotIn("TRCMUX_SEL", r.message)

    def test_a_cleared_mux_that_restores_the_flash_goes(self):
        self.assertIs(
            probe_load.preflight(0, VECTOR, cleared=True).action, probe_load.Action.GO
        )


class MuxSequenceTests(unittest.TestCase):
    def test_jlink_reads_both_words_and_clears_the_bit_after_the_lock_key(self):
        reads = probe_load.preflight_reads_jlink()
        self.assertTrue(any("0xfc00f004" in c for c in reads))
        self.assertTrue(any("0x18000000" in c for c in reads))
        clear = probe_load.clear_trcmux_jlink()
        self.assertEqual(
            clear[0], f"set *(unsigned int *)0xfc00ffb0 = {probe_load.LAR_KEY:#x}"
        )
        self.assertIn("& ~0x100000", clear[1])

    def test_probe_rs_writes_the_key_then_the_register_without_the_bit(self):
        steps = probe_load.clear_trcmux_probe_rs(
            ["probe-rs", "--chip", "R7S721020"], 0x00A00000 | probe_load.TRCMUX_SEL
        )
        self.assertEqual(steps[0][-2:], ["0xfc00ffb0", f"{probe_load.LAR_KEY:#x}"])
        self.assertEqual(steps[1][-2:], ["0xfc00f004", "0xa00000"])
        reads = probe_load.preflight_reads_probe_rs(["probe-rs", "--chip", "R7S721020"])
        self.assertEqual([c[1] for c in reads], ["read", "read"])


class DiagnoseTests(unittest.TestCase):
    UND_PC = 0xFFFF007C
    UND = 0x1B
    SVC = 0x13

    def test_cpsr_modes_are_named(self):
        for bits, name in (
            (0x10, "USR"),
            (0x11, "FIQ"),
            (0x12, "IRQ"),
            (0x13, "SVC"),
            (0x17, "ABT"),
            (0x1B, "UND"),
            (0x1F, "SYS"),
        ):
            self.assertEqual(probe_load.cpu_mode(0x600001C0 | bits), name)
        self.assertIn("0x", probe_load.cpu_mode(0x0A))

    def test_und_in_the_high_vectors_with_ff_flash_and_the_mux_set_blames_the_trace_pins(
        self,
    ):
        text = probe_load.diagnose_hold_timeout(
            self.UND_PC,
            self.UND,
            probe_load.TRCMUX_SEL,
            [FLASH_FF] * 4,
            probe_load.HOLD_REQUEST,
        )
        self.assertIn("0xffff007c", text)
        self.assertIn("UND", text)
        self.assertIn("TRCMUX_SEL set", text)
        self.assertIn("all 0xFF", text)
        self.assertIn("PHLD", text)
        self.assertIn("trace pins", text)
        self.assertIn("power-cycle", text)

    def test_ff_flash_with_the_mux_clear_blames_the_flash(self):
        text = probe_load.diagnose_hold_timeout(
            self.UND_PC, self.UND, 0, [FLASH_FF] * 4, probe_load.HOLD_REQUEST
        )
        self.assertIn("TRCMUX_SEL clear", text)
        self.assertIn("flash is unreadable", text)
        self.assertNotIn("power-cycle", text)

    def test_anything_else_is_that_the_loader_did_not_answer(self):
        text = probe_load.diagnose_hold_timeout(
            0x20090000, self.SVC, 0, [VECTOR, 0, 0, 0], 0
        )
        self.assertIn("SVC", text)
        self.assertIn("not all 0xFF", text)
        self.assertIn("did not answer", text)
        self.assertNotIn("trace pins", text)

    def test_the_mailbox_word_is_named_or_shown(self):
        for word, name in (
            (probe_load.HELD, "LHLD"),
            (probe_load.LAUNCH_REQUEST, "PLCH"),
            (0, "empty"),
        ):
            text = probe_load.diagnose_hold_timeout(0, self.SVC, 0, [VECTOR], word)
            self.assertIn(name, text)
        self.assertIn(
            "0x12345678",
            probe_load.diagnose_hold_timeout(0, self.SVC, 0, [VECTOR], 0x12345678),
        )

    def test_the_reads_cover_pc_cpsr_the_mux_the_vectors_and_the_mailbox(self):
        cmds = probe_load.diagnose_reads_jlink()
        joined = "\n".join(cmds)
        for needle in ("$pc", "$cpsr", "0xfc00f004", "0x18000000", "0x6000f000"):
            self.assertIn(needle, joined)
        mem = probe_load.diagnose_reads_probe_rs(["probe-rs", "--chip", "R7S721020"])
        self.assertEqual(len(mem), 3)


class RefusalTests(unittest.TestCase):
    def test_the_loader_s_refusal_codes_are_named(self):
        self.assertEqual(sorted(probe_load.REFUSAL_CODES), [31, 32, 33, 34, 35, 36])
        self.assertIn("CRC", probe_load.REFUSAL_CODES[31])


if __name__ == "__main__":
    unittest.main()
