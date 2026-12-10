"""Tests for stage_uf2.py: `python3 -m unittest test_stage_uf2` (from scripts/tasks/).

Gate registry-selftest (part):
    the build finds cargo-deluge in the deluge-sdk checkout its own crates come from, and runs its uf2
    packer for the host without the serial feature
"""

import json
import unittest
from pathlib import Path

import stage_uf2


class StageUf2Tests(unittest.TestCase):
    def test_the_sdk_root_is_the_checkout_holding_deluge_bsp(self):
        meta = json.dumps(
            {
                "packages": [
                    {"name": "log", "manifest_path": "/reg/log-0.4/Cargo.toml"},
                    {
                        "name": "deluge-bsp",
                        "manifest_path": "/sdk/crates/deluge-bsp/Cargo.toml",
                    },
                ]
            }
        )
        self.assertEqual(stage_uf2.sdk_root_from_metadata(meta), Path("/sdk"))

    def test_no_deluge_bsp_is_an_error(self):
        with self.assertRaises(LookupError):
            stage_uf2.sdk_root_from_metadata(json.dumps({"packages": []}))

    def test_the_host_triple_comes_from_rustc(self):
        out = "rustc 1.93.0-nightly\nbinary: rustc\nhost: x86_64-unknown-linux-gnu\nrelease: 1.93.0\n"
        self.assertEqual(stage_uf2.host_triple(out), "x86_64-unknown-linux-gnu")

    def test_the_packer_runs_from_the_sdk_without_its_serial_port(self):
        cmd = stage_uf2.uf2_command(
            Path("/sdk"),
            Path("/w/target/cargo-deluge"),
            "x86_64-unknown-linux-gnu",
            Path("/w/build/deluge.elf"),
            Path("/w/build/deluge.uf2"),
        )
        self.assertEqual(cmd[:2], ["cargo", "run"])
        for flag in ("--release", "--locked", "--no-default-features"):
            self.assertIn(flag, cmd)
        self.assertEqual(
            cmd[cmd.index("--manifest-path") + 1], "/sdk/tools/cargo-deluge/Cargo.toml"
        )
        self.assertEqual(cmd[cmd.index("--target") + 1], "x86_64-unknown-linux-gnu")
        self.assertEqual(
            cmd[cmd.index("--") + 1 :],
            ["deluge", "uf2", "/w/build/deluge.elf", "-o", "/w/build/deluge.uf2"],
        )


if __name__ == "__main__":
    unittest.main()
