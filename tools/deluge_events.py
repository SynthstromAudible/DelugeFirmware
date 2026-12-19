# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The device's event stream for the tools: the `deluge-events` decoder (tools/deluge-events), built on first use.

The decoder is $DELUGE_EVENTS when set; otherwise cargo builds it into build/cargo-harness (a no-op when fresh).
"""

from __future__ import annotations

import os
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TARGET_DIR = ROOT / "build" / "cargo-harness"


def binary() -> Path:
    """The deluge-events executable."""
    override = os.environ.get("DELUGE_EVENTS")
    if override:
        return Path(override)
    subprocess.run(
        [
            "cargo",
            "build",
            "--quiet",
            "--release",
            "-p",
            "deluge-events",
            "--target-dir",
            str(TARGET_DIR),
        ],
        cwd=ROOT,
        check=True,
    )
    return TARGET_DIR / "release" / "deluge-events"
