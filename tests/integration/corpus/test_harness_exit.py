"""A corpus run fails on the harness's own exit checks, which the driver scenario's DRV-EXIT code does not carry.

Gate corpus-harness-exit-selftest:
    `driver.harness_exit` turns a run's DRV-EXIT code into 3 where an otherwise passing run's stdout reports a render
    read of the model (RENDER-MODEL-READ n>0) or a value the records would play otherwise than the engine
    (PLAYS-RECORD-AUDIT mismatch>0), and keeps it otherwise: a corpus song whose records and engine disagree fails
    every corpus gate that loads it
"""

import unittest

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

    def test_an_unseeded_plays_read_fails_a_passing_run(self):
        self.assertEqual(
            driver.harness_exit("DRV-EXIT 0\nRENDER-PLAYS-UNSEEDED n=1\n", 0), 3
        )

    def test_a_failing_run_keeps_its_code(self):
        out = "DRV-EXIT 1\nPLAYS-RECORD-AUDIT songs mismatch=2 first=output 1:channel\n"
        self.assertEqual(driver.harness_exit(out, 1), 1)


if __name__ == "__main__":
    unittest.main()
