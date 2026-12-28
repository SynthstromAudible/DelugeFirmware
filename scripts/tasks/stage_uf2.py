"""Stage the device image's installable form, `deluge.uf2`, with deluge-sdk's own packer (`cargo deluge uf2`, through
sdk_tools), so the image format and the loader that reads it are one version. It is built without the tool's `serial`
feature, which needs no libudev.
"""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

import sdk_tools


def stage(root: Path, config_args: list[str], elf: Path, out: Path) -> int:
    """Write `out` from `elf`; 0 on success."""
    try:
        sdk, host = sdk_tools.find_sdk(root, config_args)
    except sdk_tools.SdkToolError as e:
        print(f"stage: cannot find deluge-sdk's packer: {e}", file=sys.stderr)
        return 1
    cmd = sdk_tools.cargo_deluge_command(
        sdk,
        root / "target" / "cargo-deluge",
        host,
        ["uf2", str(elf), "-o", str(out)],
        [],
    )
    try:
        return subprocess.run(cmd, cwd=root, check=False).returncode
    except FileNotFoundError as e:
        print(f"stage: cannot run cargo: {e}", file=sys.stderr)
        return 1
