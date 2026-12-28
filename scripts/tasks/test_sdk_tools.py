"""Tests for sdk_tools.py: `python3 -m unittest test_sdk_tools` (from scripts/tasks/).

The firmware runs deluge-sdk's own tools from the checkout its SDK crates come from: cargo-deluge's manifest there, its
own lockfile, for the host.
"""

import json
import subprocess
import unittest
from pathlib import Path
from unittest import mock

import sdk_tools

META = json.dumps(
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
RUSTC = "rustc 1.93.0-nightly\nbinary: rustc\nhost: x86_64-unknown-linux-gnu\nrelease: 1.93.0\n"


class SdkToolsTests(unittest.TestCase):
    def test_the_sdk_root_is_the_checkout_holding_deluge_bsp(self):
        self.assertEqual(sdk_tools.sdk_root_from_metadata(META), Path("/sdk"))

    def test_no_deluge_bsp_is_an_error(self):
        with self.assertRaises(LookupError):
            sdk_tools.sdk_root_from_metadata(json.dumps({"packages": []}))

    def test_the_host_triple_comes_from_rustc(self):
        self.assertEqual(sdk_tools.host_triple(RUSTC), "x86_64-unknown-linux-gnu")

    def test_the_tool_runs_from_the_sdk_with_its_own_lockfile_for_the_host(self):
        cmd = sdk_tools.cargo_deluge_command(
            Path("/sdk"),
            Path("/w/target/t"),
            "x86_64-unknown-linux-gnu",
            ["view", "a.elf"],
            None,
        )
        self.assertEqual(cmd[:2], ["cargo", "run"])
        for flag in ("--release", "--locked"):
            self.assertIn(flag, cmd)
        self.assertNotIn("--no-default-features", cmd)
        self.assertEqual(
            cmd[cmd.index("--manifest-path") + 1], "/sdk/tools/cargo-deluge/Cargo.toml"
        )
        self.assertEqual(cmd[cmd.index("--target-dir") + 1], "/w/target/t")
        self.assertEqual(cmd[cmd.index("--target") + 1], "x86_64-unknown-linux-gnu")
        self.assertEqual(cmd[cmd.index("--") + 1 :], ["deluge", "view", "a.elf"])

    def test_a_feature_list_replaces_the_tools_defaults(self):
        none = sdk_tools.cargo_deluge_command(Path("/s"), Path("/t"), "h", ["uf2"], [])
        self.assertIn("--no-default-features", none)
        self.assertNotIn("--features", none)
        some = sdk_tools.cargo_deluge_command(
            Path("/s"), Path("/t"), "h", ["x"], ["a", "b"]
        )
        self.assertIn("--no-default-features", some)
        self.assertEqual(some[some.index("--features") + 1], "a,b")

    def test_the_build_matches_the_run_and_names_its_binary(self):
        run = sdk_tools.cargo_deluge_command(
            Path("/s"), Path("/t"), "h", ["view"], None
        )
        build = sdk_tools.cargo_deluge_build_command(Path("/s"), Path("/t"), "h", None)
        self.assertEqual(build[:2], ["cargo", "build"])
        self.assertEqual(build[2:], run[2 : run.index("--")])
        self.assertEqual(
            sdk_tools.cargo_deluge_binary(Path("/t"), "h"),
            Path("/t/h/release/cargo-deluge"),
        )

    def test_finding_the_sdk_says_why_it_cannot(self):
        def run(argv, **kw):
            if argv[0] == "cargo":
                raise subprocess.CalledProcessError(101, argv, stderr="no network")
            return subprocess.CompletedProcess(argv, 0, RUSTC, "")

        with (
            mock.patch.object(sdk_tools.subprocess, "run", run),
            self.assertRaisesRegex(sdk_tools.SdkToolError, "no network"),
        ):
            sdk_tools.find_sdk(Path("/w"), [])

    def test_a_checkout_without_cargo_deluge_is_refused(self):
        def run(argv, **kw):
            return subprocess.CompletedProcess(
                argv, 0, META if argv[0] == "cargo" else RUSTC, ""
            )

        with (
            mock.patch.object(sdk_tools.subprocess, "run", run),
            self.assertRaisesRegex(sdk_tools.SdkToolError, "tools/cargo-deluge"),
        ):
            sdk_tools.find_sdk(Path("/w"), [])

    def test_the_lookup_reads_the_workspace_with_its_config(self):
        seen = []

        def run(argv, **kw):
            seen.append((argv, kw.get("cwd")))
            return subprocess.CompletedProcess(
                argv, 0, META if argv[0] == "cargo" else RUSTC, ""
            )

        with (
            mock.patch.object(sdk_tools.subprocess, "run", run),
            mock.patch.object(sdk_tools.Path, "is_file", lambda p: True),
        ):
            self.assertEqual(
                sdk_tools.find_sdk(Path("/w"), ["--config", "local.toml"]),
                (Path("/sdk"), "x86_64-unknown-linux-gnu"),
            )
        self.assertEqual(
            seen[0],
            (
                [
                    "cargo",
                    "--config",
                    "local.toml",
                    "metadata",
                    "--format-version",
                    "1",
                ],
                Path("/w"),
            ),
        )


if __name__ == "__main__":
    unittest.main()
