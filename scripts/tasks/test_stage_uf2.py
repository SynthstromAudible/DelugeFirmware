"""Tests for stage_uf2.py: `python3 -m unittest test_stage_uf2` (from scripts/tasks/).

The staging packs with the SDK's cargo-deluge, without its serial feature (finding the SDK is test_sdk_tools').
"""

import subprocess
import unittest
from pathlib import Path
from unittest import mock

import stage_uf2


class StageUf2Tests(unittest.TestCase):
    def staged(self, find_sdk):
        ran = []

        def run(cmd, **kw):
            ran.append(cmd)
            return subprocess.CompletedProcess(cmd, 0)

        with (
            mock.patch.object(stage_uf2.sdk_tools, "find_sdk", find_sdk),
            mock.patch.object(stage_uf2.subprocess, "run", run),
        ):
            result = stage_uf2.stage(Path("/w"), [], Path("/w/a.elf"), Path("/w/a.uf2"))
        return result, ran

    def test_the_packer_runs_without_its_serial_port(self):
        result, ran = self.staged(lambda root, cfg: (Path("/sdk"), "h"))
        self.assertEqual(result, 0)
        (cmd,) = ran
        self.assertIn("--no-default-features", cmd)
        self.assertNotIn("--features", cmd)
        self.assertEqual(cmd[cmd.index("--target-dir") + 1], "/w/target/cargo-deluge")
        self.assertEqual(
            cmd[cmd.index("--") + 1 :], ["deluge", "uf2", "/w/a.elf", "-o", "/w/a.uf2"]
        )

    def test_no_sdk_stages_nothing(self):
        def missing(root, cfg):
            raise stage_uf2.sdk_tools.SdkToolError("no deluge-bsp")

        result, ran = self.staged(missing)
        self.assertEqual((result, ran), (1, []))


if __name__ == "__main__":
    unittest.main()
