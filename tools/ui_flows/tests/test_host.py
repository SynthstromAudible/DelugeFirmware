"""Tests for the host backend: `python3 -m unittest ui_flows.tests.test_host` (from tools/)."""

import contextlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from ui_flows.backends import host as xp
from ui_flows.flow import midi_bytes, unique_scripts


class TempTest(unittest.TestCase):
    def tmp(self) -> Path:
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        return Path(d.name)

    def script(self, text: str) -> Path:
        path = self.tmp() / "p99-x.txt"
        path.write_text(text)
        return path

    def host_lines(self, text: str) -> list[str]:
        return xp.translate(self.script(text))[0].splitlines()


class TranslateTest(TempTest):
    def test_times_shift_by_the_boot_and_a_quit_follows_the_last_step(self):
        self.assertEqual(
            self.host_lines("100 snapshot boot\n300 button Play down\n"),
            ["5100 snapshot boot", "5300 button Play down", "5400 quit"],
        )

    def test_a_load_expands_to_the_presses_every_backend_makes(self):
        lines = self.host_lines("100 load AB\n")
        x_a, y_a = xp.KEYS["A"]
        x_b, y_b = xp.KEYS["B"]
        self.assertEqual(
            lines[:-1],
            [
                "5100 button Load down",
                "5120 button Load up",
                f"6600 pad {x_a} {y_a} down",
                f"6640 pad {x_a} {y_a} up",
                f"6750 pad {x_b} {y_b} down",
                f"6790 pad {x_b} {y_b} up",
                "7700 button SelectEnc down",
                "7720 button SelectEnc up",
            ],
        )
        times = [int(line.split()[0]) for line in lines]
        self.assertEqual(times, sorted(times))

    def test_a_long_turn_is_split_into_turns_the_runner_takes(self):
        self.assertEqual(
            self.host_lines("100 encoder Select +40\n")[:2],
            ["5100 encoder Select +31", "5110 encoder Select +9"],
        )

    def test_random_colour_is_dropped_and_its_pad_masked(self):
        text, masked, _ = xp.translate(
            self.script("100 random_colour 3 4\n200 snapshot a\n")
        )
        self.assertNotIn("random_colour", text)
        self.assertIn((3, 4), masked)

    def test_a_midi_step_becomes_its_bytes_in_hex(self):
        self.assertEqual(midi_bytes("cc", ["1", "74", "64"]), bytes([0xB0, 0x4A, 0x40]))
        self.assertEqual(self.host_lines("100 cc 1 74 64\n")[0], "5100 midi b04a40")

    def test_the_steps_that_are_not_panel_input_are_dropped(self):
        lines = self.host_lines(
            "100 model ClipContent 3\n200 notice Error 248\n300 released\n400 snapshot a\n"
        )
        self.assertEqual(lines, ["5400 snapshot a", "5500 quit"])

    def test_an_unknown_command_or_a_repeated_snapshot_is_refused_with_the_script_name(
        self,
    ):
        with self.assertRaisesRegex(
            ValueError, "p99-x.txt: unknown command 'frobnicate'"
        ):
            xp.translate(self.script("100 frobnicate\n"))
        with self.assertRaisesRegex(ValueError, "snapshot 'a' twice"):
            xp.translate(self.script("100 snapshot a\n200 snapshot a\n"))

    def test_a_load_name_the_pad_keyboard_cannot_type_is_refused(self):
        with self.assertRaisesRegex(ValueError, "cannot type '_'"):
            xp.translate(self.script("100 load A_B\n"))

    def test_the_deadline_grows_with_the_script_and_has_a_floor(self):
        self.assertEqual(
            xp.deadline_s(0),
            xp.DEADLINE_FLOOR_S + xp.DEADLINE_FACTOR * xp.BUDGET_MARGIN_MS // 1000,
        )
        self.assertGreater(xp.deadline_s(1_000_000), 2 * 1000)


class CardCacheTest(TempTest):
    def test_the_cache_directory_changes_with_the_image_mtime(self):
        image = self.tmp() / "bare.img"
        image.write_bytes(b"x")
        cache = self.tmp()
        os.utime(image, ns=(1_000_000_000, 1_000_000_000))
        first = xp.cache_dir_for(image, cache)
        os.utime(image, ns=(2_000_000_000, 2_000_000_000))
        second = xp.cache_dir_for(image, cache)
        self.assertNotEqual(first, second)
        self.assertEqual(first.parent, cache)
        self.assertTrue(first.name.startswith("bare@"))

    def test_a_card_manifest_is_built_here_not_left_to_the_binary(self):
        built = self.tmp()
        with mock.patch.object(xp.cards, "tree", return_value=built / "x") as tree:
            got = xp.card_tree(
                "tests/fixtures/card-midi-definition.card", self.tmp(), built
            )
        tree.assert_called_once_with(
            xp.REPO / "tests/fixtures/card-midi-definition.card",
            built / "card-midi-definition",
        )
        self.assertEqual(got, built / "x")

    def test_a_directory_card_is_used_as_it_stands(self):
        self.assertEqual(
            xp.card_tree("tests/fixtures/card", self.tmp(), self.tmp()),
            xp.REPO / "tests/fixtures/card",
        )


FAKE = """#!{python}
import os, pathlib, sys, time
got = pathlib.Path(os.environ["UI_SNAPSHOT_DIR"])
got.mkdir(parents=True, exist_ok=True)
for name in {names!r}:
    (got / name).write_text({state!r})
print("UI-SCRIPT-RESULT failures=0" if {code} == 0 else "UI-SCRIPT-RESULT failures=1", flush=True)
time.sleep({sleep})
sys.exit({code})
"""


class RunTest(TempTest):
    """run() on fake binaries: each writes the snapshots @names holding @state, sleeps @sleep seconds and exits with
    @code."""

    def fake(self, state="x", code=0, names=("a.state",), sleep=0.0) -> Path:
        path = self.tmp() / "fake"
        path.write_text(
            FAKE.format(
                python=sys.executable, state=state, code=code, names=names, sleep=sleep
            )
        )
        path.chmod(0o755)
        return path

    def run_host(
        self, binary: Path, scripts: list[Path], out: Path | None = None
    ) -> tuple[int, str, Path]:
        out = out or self.tmp()
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            failed = xp.run(binary, scripts, out, 2, self.tmp())
        return failed, printed.getvalue(), out

    def flow(self, steps: str) -> Path:
        return self.script("# card: tests/fixtures/card\n" + steps)

    def test_a_leg_writes_its_snapshots_in_its_own_directory(self):
        failed, printed, out = self.run_host(
            self.fake(), [self.flow("100 snapshot a\n")]
        )
        self.assertEqual(failed, 0, printed)
        self.assertEqual(
            sorted(p.name for p in (out / "p99-x@card").iterdir()), ["a.state"]
        )
        self.assertIn('"status": "ok"', (out / "results.json").read_text())
        self.assertTrue((out / ".work" / "logs" / "p99-x@card.log").is_file())

    def test_a_failed_leg_counts(self):
        failed, printed, _ = self.run_host(
            self.fake(code=1), [self.flow("100 snapshot a\n")]
        )
        self.assertEqual(failed, 1)
        self.assertIn("p99-x@card exit 1", printed)

    def test_a_flow_that_cannot_be_translated_fails_its_legs_and_is_named_first(self):
        failed, printed, _ = self.run_host(self.fake(), [self.flow("100 load A_B\n")])
        self.assertEqual(failed, 1)
        self.assertTrue(
            printed.startswith("UI-FLOWS-ERROR p99-x.txt: ValueError"), printed
        )

    def test_a_reused_out_holds_only_this_runs_snapshots(self):
        out = self.tmp()
        s = self.flow("100 snapshot a\n")
        self.run_host(self.fake(names=("a.state", "gone.state")), [s], out)
        failed, printed, _ = self.run_host(self.fake(), [s], out)
        self.assertEqual(failed, 0, printed)
        self.assertEqual(
            sorted(p.name for p in (out / "p99-x@card").iterdir()), ["a.state"]
        )

    def test_a_flow_named_twice_runs_once_and_two_flows_with_one_name_are_refused(self):
        s = self.flow("100 snapshot a\n")
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            self.assertEqual(unique_scripts([s, s.parent]), [s])
        self.assertTrue(
            printed.getvalue().startswith(f"UI-FLOWS-NOTE {s.parent / s.name}")
        )
        with self.assertRaisesRegex(ValueError, "share the leg name 'p99-x'"):
            unique_scripts([s, self.flow("100 snapshot a\n")])

    def test_a_run_past_its_kill_time_is_a_failed_leg(self):
        with mock.patch.object(xp, "kill_after_s", return_value=1):
            failed, printed, out = self.run_host(
                self.fake(sleep=60), [self.flow("100 snapshot a\n")]
            )
        self.assertEqual(failed, 1)
        self.assertIn("p99-x@card error: timeout", printed)
        log = (out / ".work" / "logs" / "p99-x@card.log").read_text()
        self.assertTrue(log.startswith("timeout\n"), log)
        self.assertIn("UI-SCRIPT-RESULT failures=0", log)

    def test_the_kill_time_is_past_the_apps_own_deadline(self):
        self.assertEqual(xp.kill_after_s(0), xp.deadline_s(0) + xp.TIMEOUT_GRACE_S)
        self.assertGreater(xp.TIMEOUT_GRACE_S, 0)


class TreeDefinesTest(unittest.TestCase):
    def test_a_base_whose_test_builds_names_tree_defines_configures_with_them(self):
        module = mock.Mock(TEST_TREE_DEFINES=["-DDELUGE_VERSION_FROM_GIT=OFF"])
        self.assertEqual(xp.tree_defines(module), ["-DDELUGE_VERSION_FROM_GIT=OFF"])

    def test_a_base_whose_test_builds_has_none_configures_with_none(self):
        module = mock.Mock(spec=["HOST_APP_TARGETS"])
        self.assertEqual(xp.tree_defines(module), [])


if __name__ == "__main__":
    unittest.main()
