"""Tests for ui_flows.snapshot: `python3 -m unittest ui_flows.tests.test_snapshot` (from tools/)."""

import tempfile
import unittest
from pathlib import Path

from ui_flows import snapshot as s

ROWS = tuple(tuple(1 if (x + y) % 7 == 0 else 0 for x in range(128)) for y in range(48))


def panel(**kw):
    base = {
        "oleds": (ROWS,),
        "pads": ((16, 0, 6, 65, 8),),
        "leds": (("Clip", "on"),),
        "indicators": ((72, 0, 0, 0), (255, 255, 16, 0)),
    }
    base.update(kw)
    return s.Panel(**base)


class TempDir(unittest.TestCase):
    def dir(self) -> Path:
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        return Path(d.name)


class TextForm(TempDir):
    def test_round_trips_a_window_of_two_panels_and_midi(self):
        d = self.dir()
        snap = s.Snapshot(
            panels=(panel(), panel(leds=(("Clip", "blink 500"),))), midi=b"\x90<d"
        )
        s.write(d, "held", snap)
        self.assertEqual(s.read(d, "held"), snap)
        self.assertEqual((d / "held.midi").read_text(), "90 3c 64\n")
        self.assertEqual(s.names(d), ["held"])

    def test_reads_the_host_apps_own_files(self):
        d = self.dir()
        (d / "boot.state").write_text(
            "led Clip on\npad 16 0 6 65 8\nindicator lower 72 0 0 0\nindicator upper 255 255 16 0\n"
        )
        (d / "boot.oled0.pbm").write_text(
            "P1\n128 48\n" + "\n".join(" ".join(map(str, r)) for r in ROWS) + "\n"
        )
        # golden_vt_render's `.midi`: hex pairs, a newline every 32 bytes and one at the end, even with no MIDI.
        (d / "boot.midi").write_text("\n")
        self.assertEqual(s.read(d, "boot"), s.Snapshot(panels=(panel(),)))
        (d / "boot.midi").write_text("90 3c 64 \n")
        self.assertEqual(s.read(d, "boot").midi, b"\x90\x3c\x64")
        (d / "boot.midi").write_text(" ".join(["f8"] * 31) + " f8\n90 3c 64 \n")
        self.assertEqual(s.read(d, "boot").midi, b"\xf8" * 32 + b"\x90\x3c\x64")

    def test_writes_the_host_apps_form_for_one_panel(self):
        d = self.dir()
        s.write(d, "boot", s.Snapshot(panels=(panel(),)))
        self.assertEqual(
            (d / "boot.state").read_text(),
            "led Clip on\npad 16 0 6 65 8\nindicator lower 72 0 0 0\nindicator upper 255 255 16 0\n",
        )
        self.assertEqual(
            sorted(p.name for p in d.iterdir()), ["boot.oled0.pbm", "boot.state"]
        )


class FromEmu(unittest.TestCase):
    def test_converts_an_emulator_window_collapsing_repeats(self):
        pads = [[[0, 0, 0] for _ in range(8)] for _ in range(18)]
        pads[16][0] = [6, 65, 8]
        emu = {
            "oled": [list(r) for r in ROWS],
            "pads": pads,
            "leds": {"CLIP_VIEW": True, "BACK": False},
            "gold": [[72, 0, 0, 0], [255, 255, 16, 0]],
            "flashes": [],
            "pic": {"refresh_time": 8},
            "midi": "90 3c 64",
        }
        got = s.from_emu([emu, dict(emu)], {"CLIP_VIEW": "Clip", "BACK": "Back"})
        self.assertEqual(
            got,
            s.Snapshot(panels=(panel(extras=("pic refresh_time 8",)),), midi=b"\x90<d"),
        )


class FromEmuBooleans(TempDir):
    def test_an_oled_read_as_booleans_writes_and_reads_back_as_bits(self):
        pads = [[[0, 0, 0] for _ in range(8)] for _ in range(18)]
        emu = {
            "oled": [[bool(v) for v in r] for r in ROWS],
            "pads": pads,
            "leds": {},
            "gold": [[0] * 4, [0] * 4],
        }
        got = s.from_emu([emu], {})
        d = self.dir()
        s.write(d, "boot", got)
        self.assertEqual(s.read(d, "boot"), got)
        self.assertEqual(got.panels[0].oleds, (ROWS,))


class LedNames(unittest.TestCase):
    def test_maps_indicator_leds_to_shell_button_names(self):
        names = s.led_names()
        self.assertEqual(names["CLIP_VIEW"], "Clip")
        self.assertEqual(names["AFFECT_ENTIRE"], "AffectEntire")


if __name__ == "__main__":
    unittest.main()
