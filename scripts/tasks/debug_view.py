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
        kind, eq, where = jlink.partition("=")
        if not (jlink == "USB" or (eq and where and kind in ("USB", "IP"))):
            raise ValueError(
                f"--jlink {jlink}: the view selects a probe by USB, USB=<serial> or IP=<host>"
            )
        return ["--jlink", jlink]
    if probe_host:
        return ["--jlink", f"IP={rig_lock.address(probe_host)}"]
    raise ValueError(
        "no probe: pass --jlink SELECT or --usb, or set DELUGE_PROBE_HOST to the rig's Pi"
    )


# The view's options dbt debug-view sets itself, or that would pick a source, an ELF or captures other than its own.
TASK_OPTIONS = (
    "--jlink",
    "--usb",
    "--gdb",
    "--rtt",
    "--open",
    "--elf",
    "--no-upload",
    "--capture-dir",
    "--port",
    "--midi",
)


def check_extra(extra: list[str]) -> None:
    """Refuses an option for the view (after `--`) that dbt debug-view owns or that would pick another source, ELF or
    where captures go: the view takes the first of each, so it would be ignored or would run what dbt debug-view did not
    build or lock the rig for."""
    for arg in extra:
        name = arg.partition("=")[0]
        if name in TASK_OPTIONS:
            raise ValueError(
                f"{name} after --: give dbt debug-view's own options before --"
            )


def builds(file: str | None, no_upload: bool) -> bool:
    """Whether the task builds the image: not for a named ELF, and not to attach, which decodes with the ELF of the
    image that runs (the one built before), so a rebuild of changed sources would not match it."""
    return file is None and not no_upload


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
