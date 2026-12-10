"""capture.load_elf follows probe_load's sequence through the J-Link DLL wrapper; the trace pins are cleared last."""

import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import capture
import coresight
import jlink
import probe_load

BOX = probe_load.MAILBOX + probe_load.MIRROR
WDT_START = probe_load.WDT_RESET[-1]
VECTOR = 0xEA000000


class FakeLink:
    """The DLL wrapper over a modelled loader: it holds after the watchdog reset, then takes or refuses a launch."""

    def __init__(self, hold=True, refuse=None, stuck_request=False, late_refusal=None):
        self.ops = []
        self.mem = {coresight.ICEREG_JTTRCSEL: 0, probe_load.XIP_BASE: VECTOR}
        self.hold, self.refuse, self.stuck = hold, refuse, stuck_request
        self.late_refusal = late_refusal  # (code, goes before the answer) the loader gives a few polls late
        self.reset_pending = False
        self.mux_sticks = False
        self.since_request = None

    def halt(self):
        self.ops.append(("halt",))

    def go(self):
        self.ops.append(("go",))
        if self.reset_pending:
            self.reset_pending = False
            if self.hold:
                self.mem[BOX] = probe_load.HELD
        elif self.mem.get(BOX) == probe_load.LAUNCH_REQUEST and not self.stuck:
            if self.refuse is not None:
                self.mem[BOX] = probe_load.HELD
                self.mem[BOX + probe_load.REFUSAL_CODE] = self.refuse
            else:
                self.mem[BOX] = 0
                self.since_request = 0
        elif self.since_request is not None and self.late_refusal is not None:
            self.since_request += 1
            if self.since_request == 5:
                self.mem[BOX] = probe_load.HELD
                self.mem[BOX + probe_load.REFUSAL_CODE] = self.late_refusal

    def write_u8(self, a, v):
        self.ops.append(("w8", a, v))

    def write_u16(self, a, v):
        self.ops.append(("w16", a, v))
        if (a, v) == WDT_START:
            self.reset_pending = True

    def write_u32(self, a, v):
        self.ops.append(("w32", a, v))
        if a == coresight.ICEREG_JTTRCSEL and self.mux_sticks:
            return
        self.mem[a] = v

    def read_u32(self, a):
        self.ops.append(("r32", a))
        return self.mem.get(a, 0)

    def read_reg(self, name):
        return {"R15": 0xFFFF0004, "CPSR": 0x1DB}[name]

    def write_mem(self, a, data):
        self.ops.append(("mem", a, len(data)))


class Seg:
    def __init__(self, paddr, data):
        self.paddr, self.vaddr, self.flags, self.data = paddr, paddr, 5, data


class Image:
    entry = 0x20092060

    def segments(self):
        return [Seg(0x20092060, b"\0" * 16)]


def load(link, **kw):
    log = {}
    capture.load_elf(link, Image(), log, sleep=lambda s: None, **kw)
    return log


class LoadElfTests(unittest.TestCase):
    def test_preflight_hold_reset_wait_write_launch_then_run(self):
        link = FakeLink()
        log = load(link)
        ops = link.ops
        first = lambda op: ops.index(op)
        pre = first(("r32", coresight.ICEREG_JTTRCSEL))
        syscr = first(("w8", probe_load.SYSCR3, 0x0F))
        hold = first(("w32", BOX, probe_load.HOLD_REQUEST))
        wdt = first(("w16",) + probe_load.WDT_RESET[0])
        mem = [i for i, op in enumerate(ops) if op[0] == "mem"]
        plch = first(("w32", BOX, probe_load.LAUNCH_REQUEST))
        self.assertLess(pre, syscr)
        self.assertLess(syscr, hold)
        self.assertLess(hold, wdt)
        self.assertLess(wdt, mem[0])
        self.assertEqual(ops[mem[0]], ("mem", 0x4FD92060, 16))
        self.assertEqual(ops[mem[1]], ("mem", BOX + 4, 28))
        self.assertLess(mem[1], plch)
        self.assertEqual(ops[-1], ("go",))
        self.assertEqual(log["segments"], [["0x0FD92060", 16]])
        self.assertIn("load_seconds", log)
        self.assertIn("held_after_s", log)

    def test_a_set_trace_mux_is_cleared_before_the_reset(self):
        link = FakeLink()
        link.mem[coresight.ICEREG_JTTRCSEL] = coresight.TRCMUX_SEL
        load(link)
        self.assertEqual(link.mem[coresight.ICEREG_JTTRCSEL], 0)
        clear = link.ops.index(("w32", coresight.ICEREG_LOCKACCESS, coresight.LAR_KEY))
        self.assertLess(clear, link.ops.index(("w16",) + probe_load.WDT_RESET[0]))

    def test_pins_that_stay_set_refuse_before_any_reset(self):
        link = FakeLink()
        link.mem[coresight.ICEREG_JTTRCSEL] = coresight.TRCMUX_SEL
        link.mux_sticks = True
        with self.assertRaisesRegex(jlink.JLinkError, "power-cycle"):
            load(link)
        self.assertNotIn(("w32", BOX, probe_load.HOLD_REQUEST), link.ops)
        self.assertNotIn(("w16",) + probe_load.WDT_RESET[0], link.ops)

    def test_a_blank_flash_refuses_before_any_reset(self):
        link = FakeLink()
        link.mem[probe_load.XIP_BASE] = 0xFFFFFFFF
        with self.assertRaisesRegex(jlink.JLinkError, "blank or unreadable"):
            load(link)
        self.assertNotIn(("w8", probe_load.SYSCR3, 0x0F), link.ops)

    def test_a_loader_that_never_holds_is_diagnosed(self):
        link = FakeLink(hold=False)
        with self.assertRaisesRegex(
            jlink.JLinkError, r"did not hold.*core at 0xffff0004 in UND mode"
        ):
            load(link)
        self.assertFalse([op for op in link.ops if op[0] == "mem"])

    def test_a_refusal_names_its_code(self):
        link = FakeLink(refuse=31)
        with self.assertRaisesRegex(jlink.JLinkError, "CODE 31, the request's CRC"):
            load(link)

    def test_a_refusal_after_an_empty_word_is_still_a_refusal(self):
        link = FakeLink(late_refusal=34)
        with self.assertRaisesRegex(jlink.JLinkError, "CODE 34"):
            load(link)

    def test_a_request_the_loader_never_takes_is_said_so(self):
        link = FakeLink(stuck_request=True)
        with self.assertRaisesRegex(jlink.JLinkError, "never took the launch request"):
            load(link)

    def test_a_failed_read_is_an_error_never_zero(self):
        link = FakeLink()

        def fail(a):
            raise jlink.JLinkError(f"ReadMemU32(0x{a:08X}): rc=-1")

        link.read_u32 = fail
        with self.assertRaisesRegex(jlink.JLinkError, "ReadMemU32"):
            load(link)

    def test_an_sdram_rtt_block_is_erased_before_the_launch_request(self):
        link = FakeLink()
        load(link, rtt_addr=0x0C100000)
        erase = link.ops.index(("mem", 0x4C100000, capture.RTT_CONTROL_BLOCK_BYTES))
        self.assertLess(erase, link.ops.index(("w32", BOX, probe_load.LAUNCH_REQUEST)))


class ReleaseTraceMuxTests(unittest.TestCase):
    def release(self, link):
        err = io.StringIO()
        capture.release_trace_pins(capture.MemBus(link), err)
        return err.getvalue()

    def test_clears_the_mux_and_says_nothing_when_the_flash_is_back(self):
        link = FakeLink()
        link.mem[coresight.ICEREG_JTTRCSEL] = coresight.TRCMUX_SEL
        self.assertEqual(self.release(link), "")
        self.assertEqual(link.mem[coresight.ICEREG_JTTRCSEL], 0)

    def test_warns_when_the_flash_still_reads_ff(self):
        link = FakeLink()
        link.mem[probe_load.XIP_BASE] = 0xFFFFFFFF
        self.assertIn(
            "power-cycle the Deluge before the next probe load", self.release(link)
        )

    def test_warns_when_the_flash_cannot_be_read(self):
        link = FakeLink()
        orig = link.read_u32

        def read(a):
            if a == probe_load.XIP_BASE:
                raise jlink.JLinkError("no")
            return orig(a)

        link.read_u32 = read
        self.assertIn("power-cycle", self.release(link))


if __name__ == "__main__":
    unittest.main()
