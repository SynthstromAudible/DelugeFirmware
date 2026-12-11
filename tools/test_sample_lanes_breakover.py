"""Unit tests for sample_lanes_breakover.py, over synthetic dsp_bench.py runs.

Gate sample-lanes-breakover:
    the shaper layout breakover script: tone case names parse, costs divide by blocks, samples and parts, a cold case
    loses its own run's cache sweep and a cold run without one exits 2 naming the file, the winner and breakover part
    count are right, `choice` takes cold and names a width warm disagrees on, and every batch command is printed
"""

import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path

import sample_lanes_breakover as sl

N = 128
K = 10


def record(
    case: str,
    cycles: int,
    l1d: int = 0,
    stall: int = 0,
    n: int = N,
    k: int = K,
    lanes: int = 1,
) -> dict:
    return {
        "case": case,
        "n": n,
        "k": k,
        "cycles": cycles,
        "cps": "0.00",
        "l1d_refill": l1d,
        "inst": 0,
        "dc_stall": stall,
        "issue_empty": 0,
        "neon": 0,
        "lanes": lanes,
    }


def per_sample(cost: float, parts: int) -> int:
    """The raw cycles that make @p cost cycles per voice-sample at @p parts parts."""
    return int(cost * K * N * parts)


class Runs:
    """Writes synthetic runs to a temporary directory."""

    def __init__(self) -> None:
        self.dir = tempfile.TemporaryDirectory()

    def write(self, name: str, records: list[dict]) -> str:
        path = Path(self.dir.name) / name
        path.write_text(json.dumps({"meta": {}, "records": records}))
        return str(path)

    def close(self) -> None:
        self.dir.cleanup()


def tone(
    temp: str, kind: str, parts: int, layout: str, cost: float, sweep: int = 0, **events
) -> dict:
    return record(
        f"sl_{temp}_{kind}_{parts}_{layout}",
        per_sample(cost, parts) + sweep,
        lanes=parts,
        **events,
    )


SWEEP = 500_000


class ParseTest(unittest.TestCase):
    def test_parses_a_tone_case_name(self):
        self.assertEqual(
            sl.parse_case("sl_cold_fold2_8_sample"), ("cold", "fold2", 8, "sample")
        )

    def test_ignores_other_names(self):
        self.assertIsNone(sl.parse_case("sl_cold_sweep"))
        self.assertIsNone(sl.parse_case("sl_kernel_clip_mono"))
        self.assertIsNone(sl.parse_case("calibration_loop"))


class CostTest(unittest.TestCase):
    def setUp(self):
        self.runs = Runs()

    def tearDown(self):
        self.runs.close()

    def test_warm_costs_divide_by_blocks_samples_and_parts(self):
        path = self.runs.write(
            "warm.json",
            [
                tone("warm", "fold", 2, "voice", 40.0, l1d=K * N * 2 * 3),
                tone("warm", "fold", 2, "sample", 30.0),
            ],
        )
        costs = sl.load_costs([path], N)
        self.assertAlmostEqual(
            costs[("warm", "fold", 2, "voice")].cycles, 40.0, places=2
        )
        self.assertAlmostEqual(
            costs[("warm", "fold", 2, "voice")].l1d_refill, 3.0, places=2
        )
        self.assertAlmostEqual(
            costs[("warm", "fold", 2, "sample")].cycles, 30.0, places=2
        )

    def test_cold_costs_subtract_the_sweep_of_the_same_run(self):
        path = self.runs.write(
            "cold.json",
            [
                record("sl_cold_sweep", SWEEP, l1d=K * 8192, stall=K * 1000),
                tone(
                    "cold",
                    "fold",
                    1,
                    "voice",
                    50.0,
                    sweep=SWEEP,
                    l1d=K * (8192 + N),
                    stall=K * 1000,
                ),
            ],
        )
        cost = sl.load_costs([path], N)[("cold", "fold", 1, "voice")]
        self.assertAlmostEqual(cost.cycles, 50.0, places=2)
        self.assertAlmostEqual(cost.l1d_refill, 1.0, places=2)
        self.assertAlmostEqual(cost.dc_stall, 0.0, places=2)

    def test_a_cold_run_without_its_sweep_exits_2_naming_the_file(self):
        path = self.runs.write(
            "cold-no-sweep.json", [tone("cold", "drive", 1, "voice", 50.0)]
        )
        err = io.StringIO()
        with contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as raised:
            sl.main(["table", path])
        self.assertEqual(raised.exception.code, 2)
        self.assertIn("cold-no-sweep.json", err.getvalue())
        self.assertIn("sl_cold_sweep", err.getvalue())

    def test_only_the_asked_block_size_counts(self):
        path = self.runs.write(
            "warm.json",
            [
                tone("warm", "fold", 1, "voice", 40.0),
                record("sl_warm_fold_1_voice", 1, n=32),
            ],
        )
        self.assertAlmostEqual(
            sl.load_costs([path], N)[("warm", "fold", 1, "voice")].cycles,
            40.0,
            places=2,
        )


class BreakoverTest(unittest.TestCase):
    def test_winner_and_breakover(self):
        costs = {
            (1, "voice"): 60.0,
            (1, "sample"): 30.0,
            (2, "voice"): 40.0,
            (2, "sample"): 30.0,
            (4, "voice"): 25.0,
            (4, "sample"): 30.0,
            (8, "voice"): 24.0,
            (8, "sample"): 30.0,
        }
        self.assertEqual(sl.winner(costs[(1, "voice")], costs[(1, "sample")]), "sample")
        self.assertEqual(sl.winner(costs[(4, "voice")], costs[(4, "sample")]), "voice")
        self.assertEqual(
            sl.breakover(
                {p: (costs[(p, "voice")], costs[(p, "sample")]) for p in (1, 2, 4, 8)}
            ),
            4,
        )

    def test_no_breakover_when_sample_lanes_always_win(self):
        self.assertEqual(sl.breakover({1: (60.0, 30.0), 8: (40.0, 30.0)}), "none")

    def test_a_tie_goes_to_voice_lanes(self):
        self.assertEqual(sl.winner(30.0, 30.0), "voice")


def grid(
    temp: str, sample_cost: dict[int, float], voice_cost: float = 40.0, sweep: int = 0
) -> list[dict]:
    out = []
    for kind in sl.KINDS:
        for parts in sl.PARTS:
            out.append(tone(temp, kind, parts, "voice", voice_cost, sweep=sweep))
            out.append(
                tone(
                    temp,
                    kind,
                    parts,
                    "sample",
                    sample_cost.get(parts, 50.0),
                    sweep=sweep,
                )
            )
    return out


class ChoiceTest(unittest.TestCase):
    def setUp(self):
        self.runs = Runs()

    def tearDown(self):
        self.runs.close()

    def test_choice_takes_cold_and_marks_warm_disagreement(self):
        # Warm: sample wins at 1 and 2. Cold: sample wins at 1 only, so Poly2 disagrees.
        warm = self.runs.write("warm.json", grid("warm", {1: 20.0, 2: 30.0}))
        cold = self.runs.write(
            "cold.json",
            [record("sl_cold_sweep", SWEEP)] + grid("cold", {1: 20.0}, sweep=SWEEP),
        )
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(sl.main(["choice", warm, cold]), 0)
        text = out.getvalue()
        self.assertIn("{false, false, false}, // None", text)
        self.assertIn("{true, false, false},  // Fold (warm disagrees: Poly2)", text)
        self.assertIn("// Drive", text)
        self.assertEqual(text.count("warm disagrees"), len(sl.KINDS))

    def test_table_prints_each_kind_and_temperature(self):
        warm = self.runs.write("warm.json", grid("warm", {1: 20.0}))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(sl.main(["table", warm]), 0)
        text = out.getvalue()
        self.assertIn("### warm fold", text)
        self.assertIn("| 1 | 40.00 | 20.00 | sample |", text)
        self.assertIn("breakover", text)


class BatchesTest(unittest.TestCase):
    def test_batches_cover_every_kind_warm_and_cold(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(sl.main(["batches"]), 0)
        text = out.getvalue()
        for kind in sl.KINDS:
            self.assertIn(f"DELUGE_DSP_BENCH_ONLY=sl_warm_{kind}_", text)
            self.assertIn(f"--out .superpowers/estate/sample-lanes/cold-{kind}", text)
        self.assertIn(
            "DELUGE_DSP_BENCH_ONLY=sl_kernel_ --out .superpowers/estate/sample-lanes/kernels.elf",
            text,
        )
        # A cold batch keeps the sweep and skips the other kinds' cold cases, never its own.
        cold_fold = [
            line
            for line in text.splitlines()
            if "DELUGE_DSP_BENCH_ONLY=sl_cold_" in line and "cold-fold." in line
        ]
        self.assertEqual(len(cold_fold), 1)
        self.assertIn("sl_cold_fold2_", cold_fold[0])
        self.assertNotIn("sl_cold_fold_,", cold_fold[0])
        self.assertNotIn("sl_cold_fold_ ", cold_fold[0])
        self.assertNotIn(
            "sweep", cold_fold[0].split("DELUGE_DSP_BENCH_SKIP=")[1].split()[0]
        )


if __name__ == "__main__":
    unittest.main()
