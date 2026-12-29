# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for util.cargo_target_dir, where the tasks find what cargo built (`dbt build`'s image, `dbt sim`'s binary):
CARGO_TARGET_DIR when the environment sets one (`dbt test` does, for its harnesses), else the workspace's target/."""

from __future__ import annotations

import unittest
from pathlib import Path

import util

ROOT = Path("/repo")


class CargoTargetDir(unittest.TestCase):
    def test_without_the_variable_it_is_the_workspaces(self):
        self.assertEqual(util.cargo_target_dir(ROOT, {}), ROOT / "target")

    def test_an_empty_variable_is_unset(self):
        self.assertEqual(
            util.cargo_target_dir(ROOT, {"CARGO_TARGET_DIR": ""}), ROOT / "target"
        )

    def test_a_relative_directory_is_the_roots_as_cargo_runs_there(self):
        self.assertEqual(
            util.cargo_target_dir(ROOT, {"CARGO_TARGET_DIR": "build/cargo-harness"}),
            ROOT / "build/cargo-harness",
        )

    def test_an_absolute_directory_is_itself(self):
        self.assertEqual(
            util.cargo_target_dir(ROOT, {"CARGO_TARGET_DIR": "/elsewhere/t"}),
            Path("/elsewhere/t"),
        )


if __name__ == "__main__":
    unittest.main()
