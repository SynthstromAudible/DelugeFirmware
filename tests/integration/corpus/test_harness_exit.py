"""A corpus run fails on the harness's own exit checks, which the driver scenario's DRV-EXIT code does not carry.

Gate corpus-harness-exit-selftest:
    `driver.harness_exit` turns a run's DRV-EXIT code into 3 where an otherwise passing run's stdout reports a render
    read of the model (RENDER-MODEL-READ n>0), a value the records would play otherwise than the engine
    (PLAYS-RECORD-AUDIT mismatch>0) or a row's player reached with the render live (ROW-PLAY-UNHELD), and keeps it
    otherwise: a corpus song whose records and engine disagree fails every corpus gate that loads it; and the clone
    runner counts an exit 3 as its no-clip skip only beside the driver's SKIP line, so an audit's 3 is a regression
"""

import unittest

import clip_clone_run
import driver


class HarnessExit(unittest.TestCase):
    def test_a_clean_run_keeps_its_code(self):
        out = "DRV-EXIT 0\nRENDER-MODEL-READ n=0\nPLAYS-RECORD-AUDIT songs mismatch=0 first=none\n"
        self.assertEqual(driver.harness_exit(out, 0), 0)

    def test_a_plays_mismatch_fails_a_passing_run(self):
        out = "DRV-EXIT 0\nPLAYS-RECORD-AUDIT songs mismatch=2 first=drum 4:arp.num_octaves\n"
        self.assertEqual(driver.harness_exit(out, 0), 3)

    def test_a_render_model_read_fails_a_passing_run(self):
        self.assertEqual(
            driver.harness_exit("DRV-EXIT 0\nRENDER-MODEL-READ n=1\n", 0), 3
        )

    def test_a_row_player_reached_unheld_fails_a_passing_run(self):
        out = "DRV-EXIT 0\nROW-PLAY-UNHELD writes=1 reads=0\n"
        self.assertEqual(driver.harness_exit(out, 0), 3)

    def test_a_failing_run_keeps_its_code(self):
        out = "DRV-EXIT 1\nPLAYS-RECORD-AUDIT songs mismatch=2 first=output 1:channel\n"
        self.assertEqual(driver.harness_exit(out, 1), 1)


class CloneOutcome(unittest.TestCase):
    def test_a_skip_line_with_exit_3_is_the_no_clip_skip(self):
        r = driver.Result(
            3, "LOADED\n", f"{clip_clone_run.SKIP_NOCLIP_LINE} in song.XML\n"
        )
        self.assertEqual(clip_clone_run.outcome(r), "skip_noclip")

    def test_an_audit_exit_3_after_the_load_is_a_regression(self):
        r = driver.Result(
            3, "LOADED\nclip_clone: OK\nROW-PLAY-UNHELD writes=1 reads=0\n", ""
        )
        self.assertEqual(clip_clone_run.outcome(r), "regress")


if __name__ == "__main__":
    unittest.main()
