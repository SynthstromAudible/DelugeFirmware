"""Tests for the ui_flows command line: `python3 -m unittest ui_flows.tests.test_cli` (from tools/)."""

import contextlib
import io
import tempfile
import unittest
from pathlib import Path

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
        a = self.parse("compare --a A --b B --out O --cross-backend")
        self.assertEqual(
            (a.command, a.a, a.b, a.backend, a.cross_backend, a.flows),
            ("compare", "A", "B", None, True, []),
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
            printed.getvalue().splitlines()[-1], "UI-FLOWS legs=1 snapshots=1 differ=1"
        )


if __name__ == "__main__":
    unittest.main()
