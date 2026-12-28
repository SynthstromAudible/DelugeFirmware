"""`dbt debug-view`'s choices, apart from running anything: where the stream comes from, the view's arguments, and
which rig a run holds (tools/rig_lock.py).
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import rig_lock


def source_args(usb: bool, jlink: str | None, probe_host: str | None) -> list[str]:
    """The view's source: USB, or J-Link through the probe @p jlink selects, else the rig's (@p probe_host, an ssh
    destination, selected by its address)."""
    if usb:
        return ["--usb"]
    if jlink:
        return ["--jlink", jlink]
    if probe_host:
        return ["--jlink", f"IP={rig_lock.address(probe_host)}"]
    raise ValueError(
        "no probe: pass --jlink SELECT or --usb, or set DELUGE_PROBE_HOST to the rig's Pi"
    )


def view_args(
    source: list[str], elf: Path, no_upload: bool, capture_dir: Path, extra: list[str]
) -> list[str]:
    """`cargo deluge view`'s arguments: the ELF last, where the view takes it."""
    attach = ["--no-upload"] if no_upload else []
    return [
        "view",
        *source,
        *attach,
        "--capture-dir",
        str(capture_dir),
        *extra,
        str(elf),
    ]


def rig_host(source: list[str]) -> str | None:
    """The ssh host of the rig a run with @p source holds; None when it reads no remote probe."""
    if source[:1] != ["--jlink"]:
        return None
    return rig_lock.host_of(source[1])


def exit_code(returncode: int) -> int:
    """dbt's exit code for the view's @p returncode: a view ended by signal N (Python's -N) exits 128 + N, as a shell
    reports it."""
    return 128 - returncode if returncode < 0 else returncode
