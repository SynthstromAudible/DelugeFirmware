"""A corpus run fails on the harness's own exit checks, which the driver scenario's DRV-EXIT code does not carry.

Gate corpus-harness-exit-selftest:
    `driver.harness_exit` turns a run's DRV-EXIT code into 3 where an otherwise passing run's process exited non-zero
    (golden_vt_render exits 3 on any of its own checks) or its stdout reports a render read of the model
    (RENDER-MODEL-READ n>0), a value the records would play otherwise than the engine (PLAYS-RECORD-AUDIT mismatch>0)
    or a row's player reached with the render live (ROW-PLAY-UNHELD), and keeps it otherwise; `driver.run` fails such
    a run and names the process's code on its stderr (HARNESS-EXIT); and the clone runner counts an exit 3 as its
    no-clip skip only beside the driver's SKIP line with the harness's own exit clean, so an audit's 3 is a regression
"""

import os
import stat
import tempfile
import unittest

import clip_clone_run
import driver


class HarnessExit(unittest.TestCase):
    def test_a_clean_run_keeps_its_code(self):
        out = "DRV-EXIT code=0\nRENDER-MODEL-READ n=0\nPLAYS-RECORD-AUDIT songs mismatch=0 first=none\n"
        self.assertEqual(driver.harness_exit(out, 0, 0), 0)

    def test_a_plays_mismatch_fails_a_passing_run(self):
        out = "DRV-EXIT code=0\nPLAYS-RECORD-AUDIT songs mismatch=2 first=drum 4:arp.num_octaves\n"
        self.assertEqual(driver.harness_exit(out, 0), 3)

    def test_a_render_model_read_fails_a_passing_run(self):
        self.assertEqual(
            driver.harness_exit("DRV-EXIT code=0\nRENDER-MODEL-READ n=1\n", 0), 3
        )

    def test_a_row_player_reached_unheld_fails_a_passing_run(self):
        out = "DRV-EXIT code=0\nROW-PLAY-UNHELD writes=1 reads=0\n"
        self.assertEqual(driver.harness_exit(out, 0), 3)

    def test_a_harness_exit_3_fails_a_passing_run_whatever_its_lines(self):
        out = "DRV-EXIT code=0\nRENDER-NOTE-WRITE n=1\n"
        self.assertEqual(driver.harness_exit(out, 0, 3), 3)

    def test_a_failing_run_keeps_its_code(self):
        out = "DRV-EXIT code=1\nPLAYS-RECORD-AUDIT songs mismatch=2 first=output 1:channel\n"
        self.assertEqual(driver.harness_exit(out, 1, 3), 1)


class RunReadsTheHarnessExit(unittest.TestCase):
    """driver.run over a stand-in harness that passes the driver's verdict and exits 3, as a failed check leaves it."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.binary = os.path.join(self.tmp.name, "harness")
        with open(self.binary, "w", encoding="utf-8") as fh:
            fh.write(
                "#!/bin/sh\necho 'DRV-EXIT code=0'\necho 'TRACK-TABLE-MISMATCH n=1'\nexit 3\n"
            )
        os.chmod(self.binary, os.stat(self.binary).st_mode | stat.S_IXUSR)

    def tearDown(self):
        self.tmp.cleanup()

    def test_a_captured_run_fails_and_names_the_harness_exit(self):
        r = driver.run(self.binary, "any", [])
        self.assertEqual(
            (r.returncode, r.harness_code, "HARNESS-EXIT code=3" in r.stderr),
            (3, 3, True),
        )

    def test_a_direct_run_fails(self):
        r = driver.run(self.binary, "any", [], direct=True)
        self.assertEqual((r.returncode, r.harness_code), (3, 3))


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

    def test_a_skip_whose_harness_checks_failed_is_a_regression(self):
        r = driver.Result(
            3, "LOADED\n", f"{clip_clone_run.SKIP_NOCLIP_LINE} in song.XML\n", 3
        )
        self.assertEqual(clip_clone_run.outcome(r), "regress")


if __name__ == "__main__":
    unittest.main()
