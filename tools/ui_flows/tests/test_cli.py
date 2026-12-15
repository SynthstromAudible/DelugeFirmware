"""Tests for the ui_flows command line: `python3 -m unittest ui_flows.tests.test_cli` (from tools/)."""

import contextlib
import io
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from ui_flows import cli
from ui_flows import snapshot as s

R0 = tuple(tuple(0 for _ in range(128)) for _ in range(48))
R1 = tuple(tuple(1 if x == 3 else 0 for x in range(128)) for _ in range(48))


def snap(rows):
    return s.Snapshot((s.Panel((rows,), (), (), ()),))


class Parse(unittest.TestCase):
    def parse(self, line: str):
        return cli.parser().parse_args(line.split())

    def test_run(self):
        a = self.parse("run --backend host --build B --out O -j 4 f1 d2")
        self.assertEqual(
            (a.command, a.backend, a.build, a.out, a.j),
            ("run", "host", Path("B"), Path("O"), 4),
        )
        self.assertEqual(a.flows, [Path("f1"), Path("d2")])

    def test_compare_two_runs(self):
        a = self.parse("compare --a A --b B --out O")
        self.assertEqual(
            (a.command, a.a, a.b, a.backend, a.flows), ("compare", "A", "B", None, [])
        )

    def test_compare_two_builds_on_one_backend(self):
        a = self.parse("compare --backend host --a A --b B --out O f1")
        self.assertEqual(
            (a.backend, a.a, a.b, a.flows), ("host", "A", "B", [Path("f1")])
        )

    def test_compare_two_backends_on_one_build(self):
        a = self.parse(
            "compare --a-backend device --b-backend emu --build E --out O f1"
        )
        self.assertEqual(
            (a.a_backend, a.b_backend, a.build), ("device", "emu", Path("E"))
        )

    def test_worktree(self):
        a = self.parse("worktree abc123 -j 6")
        self.assertEqual((a.command, a.rev, a.j), ("worktree", "abc123", 6))


class CompareRuns(unittest.TestCase):
    def tmp(self) -> Path:
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        return Path(d.name)

    def test_a_differing_snapshot_exits_1_and_equal_runs_exit_0(self):
        a, b, out = self.tmp(), self.tmp(), self.tmp()
        s.write(a / "leg", "boot", snap(R0))
        s.write(b / "leg", "boot", snap(R0))
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            self.assertEqual(
                cli.main(["compare", "--a", str(a), "--b", str(b), "--out", str(out)]),
                0,
            )
            s.write(b / "leg", "boot", snap(R1))
            self.assertEqual(
                cli.main(["compare", "--a", str(a), "--b", str(b), "--out", str(out)]),
                1,
            )
        self.assertEqual(
            printed.getvalue().splitlines()[-1],
            "UI-FLOWS legs=1 snapshots=1 differ=1 failed=0",
        )


class Dispatch(unittest.TestCase):
    """compare's runs: which backend runs what, in which order, with which settings, and the exit codes."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.d = Path(tmp.name)
        self.flow = self.d / "d01-a.txt"
        self.flow.write_text("# card: tests/fixtures/card\n100 snapshot boot\n")
        self.calls = []

    def backend(self, name, failed=0):
        def run(build, scripts, out, *args, **kw):
            self.calls.append((name, out.name, kw))
            out.mkdir(parents=True, exist_ok=True)
            return failed

        return mock.patch.object(getattr(cli, name), "run", run)

    def main(self, *argv):
        with (
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            try:
                return cli.main([*argv, "--out", str(self.d / "out"), str(self.flow)])
            except SystemExit as e:  # a usage error, from argparse
                return e.code

    def test_the_device_runs_first_and_hands_the_emulator_its_settings(self):
        with self.backend("device"), self.backend("emu"):
            rc = self.main(
                "compare",
                "--a-backend",
                "emu",
                "--b-backend",
                "device",
                "--build",
                "x.elf",
                "--host",
                "probe",
            )
        self.assertEqual(rc, 0)
        (first, side_b, dev), (second, side_a, em) = self.calls
        self.assertEqual((first, side_b, second, side_a), ("device", "b", "emu", "a"))
        self.assertTrue(dev["settings"])
        self.assertEqual(em["flash"], self.d / "out" / "b" / ".work" / "flash.bin")
        self.assertEqual((em["din_out"], em["first_only"]), (False, True))

    def test_a_given_flash_is_the_emulators_and_the_rig_is_not_read(self):
        flash = self.d / "flash.bin"
        with self.backend("device"), self.backend("emu"):
            self.main(
                "compare",
                "--a-backend",
                "device",
                "--b-backend",
                "emu",
                "--build",
                "x.elf",
                "--host",
                "probe",
                "--flash",
                str(flash),
            )
        (_, _, dev), (_, _, em) = self.calls
        self.assertFalse(dev["settings"])
        self.assertEqual(em["flash"], flash)

    def test_each_side_saves_its_cards_apart(self):
        with self.backend("emu"):
            self.main(
                "compare",
                "--backend",
                "emu",
                "--a",
                "a.elf",
                "--b",
                "b.elf",
                "--save-card",
                str(self.d / "cards"),
            )
        self.assertEqual(
            [kw["save_card"] for _, _, kw in self.calls],
            [self.d / "cards" / "a", self.d / "cards" / "b"],
        )

    def test_a_failed_leg_exits_2(self):
        with self.backend("emu", failed=1):
            rc = self.main(
                "compare", "--backend", "emu", "--a", "a.elf", "--b", "b.elf"
            )
        self.assertEqual(rc, 2)

    def test_the_host_app_is_not_a_cross_backend_side(self):
        self.assertEqual(
            self.main(
                "compare", "--a-backend", "host", "--b-backend", "emu", "--build", "x"
            ),
            cli.EXIT_USAGE,
        )

    def test_a_setup_error_exits_3(self):
        twin = self.d / "sub" / "d01-a.txt"
        twin.parent.mkdir()
        twin.write_text(self.flow.read_text())
        with contextlib.redirect_stderr(io.StringIO()):
            rc = cli.main(
                [
                    "run",
                    "--backend",
                    "emu",
                    "--build",
                    "x.elf",
                    "--out",
                    str(self.d / "o"),
                    str(self.flow),
                    str(twin),
                ]
            )
        self.assertEqual(rc, cli.EXIT_USAGE)

    def test_a_busy_rig_exits_with_the_locks_code(self):
        def busy(*a, **kw):
            raise cli.device.rig_lock.RigBusy("a long bench holds it")

        with mock.patch.object(cli.device, "run", busy):
            rc = self.main(
                "run", "--backend", "device", "--build", "x.elf", "--host", "probe"
            )
        self.assertEqual(rc, cli.device.rig_lock.EXIT_BUSY)


if __name__ == "__main__":
    unittest.main()
