"""Tests for the emulator backend: `python3 -m unittest ui_flows.tests.test_emu` (from tools/)."""

import contextlib
import io
import socket
import subprocess
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

from ui_flows import REPO
from ui_flows.backends import emu
from ui_flows.flow import button_table, check_steps, parse_script

P01 = REPO / "tests/ui-scripts/flows/p01-views.txt"


class FakeSession:
    """A panel that is lit and still from the start, on a clock that jumps to each stop."""

    def __init__(self):
        self.t = 0
        self.calls = []
        self.q = self

    def execute(self, _cmd):
        return None

    def hmp(self, _cmd):
        return ""

    def vclock_ns(self):
        return self.t

    def run_until(self, ns, timeout=120.0):
        self.t = max(self.t, ns)

    def button(self, x, y, down):
        self.calls.append(("button", x, y, down, self.t))

    def pad_event(self, x, y, down):
        self.calls.append(("pad", x, y, down, self.t))

    def encoder(self, index, detents):
        self.calls.append(("encoder", index, detents, self.t))

    def read_oled(self):
        return [[True] * 128] + [[False] * 128] * 47

    def read_pads(self, flashes=True):
        return [[(1, 2, 3)] * 8 for _ in range(18)]

    def read_leds(self):
        return {"PLAY": False}

    def read_gold_knob(self):
        return [[0] * 4, [0] * 4]

    def read_pad_flashes(self):
        return []

    def read_pic_settings(self):
        return {"refresh_time": 23, "dimmer_interval": 0}

    def screenshot(self, path):
        Path(path).write_bytes(b"")

    def assert_no_aborts(self):
        return None


class SessionSeam(unittest.TestCase):
    def test_run_flow_uses_the_given_session(self):
        fake = FakeSession()
        with tempfile.TemporaryDirectory() as tmp:
            snaps = emu.run_flow(
                None,
                None,
                None,
                P01,
                Path(tmp),
                button_table(),
                session=lambda _out: contextlib.nullcontext(fake),
            )
        session_xy = button_table()["Session"]
        presses = [c for c in fake.calls if c[0] == "button"]
        # The script's first gesture is Session down at 300 ms after boot, then up at 320.
        self.assertEqual(presses[0][1:4], (*session_xy, True))
        self.assertEqual(presses[1][1:4], (*session_xy, False))
        self.assertEqual(presses[1][4] - presses[0][4], 20_000_000)
        self.assertEqual(list(snaps)[:3], ["boot", "song", "song-again"])

    def test_midi_steps_go_to_a_session_that_takes_midi(self):
        fake = FakeSession()
        sent = []
        fake.midi = sent.append
        script = "100 note 2 60 100\n200 cc 16 74 64\n300 snapshot after\n400 quit\n"
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "midi.txt"
            path.write_text(script)
            emu.run_flow(
                None,
                None,
                None,
                path,
                Path(tmp) / "out",
                button_table(),
                session=lambda _out: contextlib.nullcontext(fake),
            )
        self.assertEqual(sent, ["91 3c 64", "bf 4a 40"])

    def test_a_random_colour_pad_reads_lit_or_unlit(self):
        fake = FakeSession()
        fake.read_pads = lambda flashes=True: [
            [(fake.t % 97 + 1, 0, 0)] * 8 for _ in range(18)
        ]
        # The pads change at every sample, so the panel never settles: boot at virtual time 0.
        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(emu, "boot", return_value=0),
        ):
            path = Path(tmp) / "random.txt"
            path.write_text("100 random_colour 0 0\n200 snapshot s\n1200 quit\n")
            snaps = emu.run_flow(
                None,
                None,
                None,
                path,
                Path(tmp) / "out",
                button_table(),
                session=lambda _out: contextlib.nullcontext(fake),
            )
        panels = snaps["s"].panels
        self.assertGreater(
            len({next(q for q in p.pads if q[:2] == (1, 0)) for p in panels}), 1
        )
        self.assertEqual(
            {next(q for q in p.pads if q[:2] == (0, 0)) for p in panels},
            {(0, 0, 1, 1, 1)},
        )

    def test_a_run_without_din_out_carries_no_din_midi(self):
        fake = FakeSession()
        with tempfile.TemporaryDirectory() as tmp:
            snaps = emu.run_flow(
                None,
                None,
                None,
                P01,
                Path(tmp),
                button_table(),
                session=lambda _out: contextlib.nullcontext(fake),
                din_out=False,
            )
        self.assertEqual({s.midi for s in snaps.values()}, {b""})

    def test_din_midi_is_what_the_image_sent_since_the_previous_window(self):
        fake = FakeSession()
        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(
                emu.DinListener,
                "take",
                side_effect=[b"\xf8", b"\xb0\x07\x64", b""],
            ),
        ):
            path = Path(tmp) / "din.txt"
            path.write_text("100 snapshot first\n300 snapshot second\n500 quit\n")
            snaps = emu.run_flow(
                None,
                None,
                None,
                path,
                Path(tmp) / "out",
                button_table(),
                session=lambda _out: contextlib.nullcontext(fake),
            )
        # Boot's f8 belongs to no window.
        self.assertEqual(snaps["first"].midi, b"\xb0\x07\x64")
        self.assertEqual(snaps["second"].midi, b"")

    def test_a_saved_card_run_writes_a_copy_of_the_card_and_keeps_it(self):
        fake = FakeSession()
        launched = {}

        def launch(elf, sd, sock, extra, out, env, audio, midi):
            launched.update(sd=sd, extra=extra)
            Path(sd).write_bytes(
                b"saved by the image"
            )  # what a save script's run leaves on its card
            return contextlib.nullcontext(fake)

        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(emu, "launch_emulator", side_effect=launch),
        ):
            card = Path(tmp) / "card.img"
            card.write_bytes(b"the card as given")
            kept = Path(tmp) / "kept" / "card.img"
            path = Path(tmp) / "save.txt"
            path.write_text("100 snapshot s\n200 quit\n")
            emu.run_flow(
                Path(tmp) / "x.elf",
                card,
                None,
                path,
                Path(tmp) / "out",
                button_table(),
                save_card=kept,
            )
            self.assertEqual(launched["sd"], kept)
            self.assertNotIn("-snapshot", launched["extra"])
            self.assertEqual(card.read_bytes(), b"the card as given")
            self.assertEqual(kept.read_bytes(), b"saved by the image")

    def _run_script(self, text):
        fake = FakeSession()
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "bad.txt"
            path.write_text(text)
            return emu.run_flow(
                None,
                None,
                None,
                path,
                Path(tmp) / "out",
                button_table(),
                session=lambda _out: contextlib.nullcontext(fake),
            )

    def test_an_unknown_command_is_refused(self):
        with self.assertRaisesRegex(ValueError, "unknown command 'random_color'"):
            self._run_script("100 random_color 0 0\n200 snapshot s\n")

    def test_a_repeated_snapshot_name_is_refused(self):
        with self.assertRaisesRegex(ValueError, "snapshot 's' twice"):
            self._run_script("100 snapshot s\n200 snapshot s\n")

    def test_every_flow_parses(self):
        scripts = [
            path
            for d in ("flows", "flows-card", "flows-songs", "device")
            for path in sorted((REPO / "tests/ui-scripts" / d).rglob("*.txt"))
        ]
        self.assertTrue(scripts)
        for path in scripts:
            with self.subTest(path.name):
                check_steps(path, parse_script(path))


class DinOutput(unittest.TestCase):
    """delugemu sends each DIN byte as a datagram of its own, more than a socket's receive queue holds."""

    def test_a_long_gap_of_dense_output_loses_nothing(self):
        with (
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as rx,
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as tx,
        ):
            rx.bind(("127.0.0.1", 0))
            rx.setblocking(False)
            # Far more datagrams than the receive queue holds, in bursts it does.
            sent = bytes(i % 128 for i in range(5000))
            with emu.DinListener(rx) as din:
                for i, b in enumerate(sent):
                    tx.sendto(bytes([b]), rx.getsockname())
                    if i % 50 == 49:
                        time.sleep(0.002)
                self.assertEqual(din.take(), sent)
                self.assertEqual(din.take(), b"")


class Legs(unittest.TestCase):
    def _script(self, d, name, *cards):
        path = Path(d) / name
        path.write_text(
            "".join(f"# card: {c}\n" for c in cards) + "100 snapshot boot\n"
        )
        return path

    def test_scripts_run_on_each_header_card_grouped_in_first_seen_order(self):
        with tempfile.TemporaryDirectory() as d:
            a = self._script(d, "p01-a.txt", "content/bare.img", "tests/fixtures/card")
            b = self._script(d, "p02-b.txt", "tests/fixtures/card")
            got, headerless = emu.legs([a, b])
        self.assertEqual(
            [(label, s) for label, _, s in got],
            [("content-bare", [a]), ("card", [a, b])],
        )
        self.assertEqual(got[1][1], REPO / "tests/fixtures/card")
        self.assertEqual(headerless, [])

    def test_first_only_runs_each_script_on_its_first_card_as_the_rig_does(self):
        with tempfile.TemporaryDirectory() as d:
            a = self._script(d, "p01-a.txt", "content/bare.img", "tests/fixtures/card")
            got, _ = emu.legs([a], first_only=True)
        self.assertEqual([(label, s) for label, _, s in got], [("content-bare", [a])])

    def test_a_script_without_a_header_runs_nowhere(self):
        with tempfile.TemporaryDirectory() as d:
            a = self._script(d, "p01-a.txt")
            self.assertEqual(emu.legs([a]), ([], [a]))

    def test_one_script_on_two_cards_runs_on_two_monitor_sockets(self):
        a = emu.qmp_socket(Path("/runs/card-a/p01-views/ref"))
        b = emu.qmp_socket(Path("/runs/card-b/p01-views/ref"))
        self.assertNotEqual(a, b)
        self.assertEqual(a, emu.qmp_socket(Path("/runs/card-a/p01-views/ref")))
        # A Unix socket's path is at most 107 bytes.
        self.assertLess(len(emu.qmp_socket(Path("/" + "x" * 300))), 108)

    def test_two_cards_with_one_label_are_refused(self):
        with (
            tempfile.TemporaryDirectory() as d,
            self.assertRaisesRegex(ValueError, "card: one label for"),
        ):
            a = self._script(d, "p01-a.txt", "tests/fixtures/card")
            b = self._script(d, "p02-b.txt", f"{d}/card")
            emu.legs([a, b])

    def test_an_image_is_its_own_sd(self):
        self.assertEqual(
            emu.sd_image(Path("/x/a.img"), Path("/unused"), Path("/unused")),
            (Path("/x/a.img"), False),
        )


class Run(unittest.TestCase):
    """run(): each leg's snapshots in its own directory, and no card image left behind, whatever the run does."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.d = Path(tmp.name)
        self.script = self.d / "p01-a.txt"
        self.script.write_text("100 snapshot boot\n")
        self.out = self.d / "out"

    def legs(self, *labels):
        return mock.patch.object(
            emu,
            "legs",
            return_value=(
                [(label, self.d / label, [self.script]) for label in labels],
                [],
            ),
        )

    @staticmethod
    def made(card, at, delugemu):
        """An sd_image that builds the image and its card tree, as mksd.sh and card-manifest do."""
        at.parent.mkdir(parents=True, exist_ok=True)
        at.write_bytes(b"img")
        at.with_suffix(".tree").mkdir()
        return at, True

    def run_quietly(self):
        with contextlib.redirect_stdout(io.StringIO()) as printed:
            return emu.run(
                self.d / "x.elf", [self.script], self.out, 1, delugemu=self.d
            ), printed.getvalue()

    def cards(self):
        return sorted(p.name for p in (self.out / ".work" / "cards").iterdir())

    def test_a_leg_writes_its_snapshots_and_the_image_goes(self):
        boot = emu.snapshot.Snapshot(
            (emu.snapshot.Panel((((0,) * 128,) * 48,), (), (), ()),)
        )
        with (
            self.legs("a"),
            mock.patch.object(emu, "sd_image", self.made),
            mock.patch.object(emu, "run_flow", return_value={"boot": boot}),
        ):
            failed, printed = self.run_quietly()
        self.assertEqual(failed, 0, printed)
        self.assertEqual(emu.snapshot.read(self.out / "p01-a@a", "boot"), boot)
        self.assertEqual(self.cards(), [])

    def test_a_card_that_does_not_image_fails_its_legs_and_leaves_no_image(self):
        def sd_image(card, at, delugemu):
            if card.name == "b":
                raise subprocess.CalledProcessError(1, ["mksd.sh"])
            return self.made(card, at, delugemu)

        with (
            self.legs("a", "b"),
            mock.patch.object(emu, "sd_image", sd_image),
            mock.patch.object(emu, "run_flow", return_value={}),
        ):
            failed, printed = self.run_quietly()
        self.assertEqual(failed, 1)
        self.assertIn("p01-a@b error: card", printed)
        self.assertEqual(self.cards(), [])

    def test_a_card_tool_missing_fails_its_legs_and_leaves_no_image(self):
        def sd_image(card, at, delugemu):
            if card.name == "b":
                raise FileNotFoundError("mksd.sh")
            return self.made(card, at, delugemu)

        with (
            self.legs("a", "b"),
            mock.patch.object(emu, "sd_image", sd_image),
            mock.patch.object(emu, "run_flow", return_value={}),
        ):
            failed, printed = self.run_quietly()
        self.assertEqual(failed, 1)
        self.assertIn("p01-a@b error: card", printed)
        self.assertEqual(self.cards(), [])

    def test_a_flow_with_no_header_is_a_failed_leg(self):
        with mock.patch.object(emu, "run_flow", side_effect=AssertionError("ran")):
            failed, printed = self.run_quietly()
        self.assertEqual(failed, 1)
        self.assertIn("p01-a@nocard error: no `# card:` header", printed)
        results = emu.json.loads((self.out / "results.json").read_text())
        self.assertEqual(results["backend"], "emu")

    def test_a_failed_run_is_a_failed_leg(self):
        with (
            self.legs("a"),
            mock.patch.object(emu, "sd_image", self.made),
            mock.patch.object(
                emu,
                "run_flow",
                side_effect=RuntimeError("the panel never settled after boot"),
            ),
        ):
            failed, printed = self.run_quietly()
        self.assertEqual(failed, 1)
        self.assertIn("p01-a@a error: RuntimeError", printed)

    def test_the_built_images_go_when_a_run_is_interrupted(self):
        with (
            self.legs("a"),
            mock.patch.object(emu, "sd_image", self.made),
            mock.patch.object(emu, "run_flow", side_effect=KeyboardInterrupt),
            self.assertRaises(KeyboardInterrupt),
        ):
            self.run_quietly()
        self.assertEqual(self.cards(), [])


if __name__ == "__main__":
    unittest.main()
