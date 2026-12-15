"""The device backend: play flows on the real Deluge on the J-Trace rig.

The rig boots ELF (a `rig-harness` build: tools/bench_image.py --features rig-harness) once per flow through
tools/rig_session.py and drives it in real time, sampling each snapshot's window as the emulator backend does
(ui_flows/backends/emu.py's `run_flow`, with the rig's session). Panel state the device cannot report the same way as
delugemu: the pads during a PIC scroll animation (the PIC moves them itself; tools/rig_session.py records when it
scrolled). The rig's MIDI is USB, so a run has no DIN output: MIDI steps go to the Deluge's USB-MIDI through `amidi`
on the probe host (`midi_port`).

The rig holds one card at a time: every flow of a run names the same card first, and its legs are named by it. With
`settings`, the rig's own settings sector is read first (read only: the core is halted for the copy, and QSPI is never
written) into the run's .work/flash.bin, so an emulator run of the same flows can start from the same settings. The rig
is parked dark and its probe server stopped after the run, whatever happened.
"""

from __future__ import annotations

import base64
import json
import shutil
import sys
import time
from pathlib import Path

from ui_flows import REPO, cards, snapshot
from ui_flows.backends import emu
from ui_flows.flow import button_table

sys.path.insert(0, str(REPO / "tools"))

import device_check
import rig
import rig_lock
from rig_session import DeviceSession

WORK = emu.WORK

# libdeluge's settings sector: the absolute symbol the image exports its flash offset as
# (deluge-bsp's flash::DELUGE_SETTINGS_OFFSET, through src/platform/device/src/peripherals/flash.rs), the
# sector's size, and the uncached window the flash is memory-mapped at.
SETTINGS_OFFSET_SYMBOL = "deluge_settings_flash_offset"
SETTINGS_BYTES = 0x1000
UNCACHED_FLASH = 0x5800_0000


def settings_offset(elf: Path, symbols=None) -> int:
    """The settings sector's flash offset in the image `elf`, from its exported symbol."""
    found = (symbols or device_check.symbols)(elf)
    if SETTINGS_OFFSET_SYMBOL not in found:
        raise ValueError(
            f"{elf} exports no {SETTINGS_OFFSET_SYMBOL}: not a Rust-BSP image, or one older than the export"
        )
    return found[SETTINGS_OFFSET_SYMBOL]


def settings_flash_image(sector: bytes, offset: int) -> bytes:
    """A delugemu flash file (the array by flash address, erased elsewhere) holding `sector` as the settings at
    flash offset `offset`."""
    if len(sector) != SETTINGS_BYTES:
        raise ValueError(
            f"settings read gave {len(sector)} bytes, not {SETTINGS_BYTES}"
        )
    if not any(sector):
        raise ValueError("settings read all zero: the flash window was not readable")
    return b"\xff" * offset + sector


# How a script's run on the device can fail without the tool itself being wrong: the link (ConnectionError,
# TimeoutError), the device's answers (RuntimeError, AssertionError), and the script (ValueError, KeyError,
# NotImplementedError: a bad `midi` step, an unknown button, a step delugemu cannot run).
SCRIPT_FAILURES = (
    ConnectionError,
    TimeoutError,
    RuntimeError,
    AssertionError,
    ValueError,
    KeyError,
    NotImplementedError,
)


def parked_after(host: str, run, *args, park=None, stop=None):
    """`run(*args)`, then the panel parked dark and the probe server stopped, whatever `run` did."""
    try:
        return run(*args)
    finally:
        (park or (lambda h: rig.park(h, rig.DEFAULT_PARK)))(host)
        (stop or rig.stop)(host)


def retried(run, *args, tries: int = 2, **kwargs):
    """`run(*args, **kwargs)`, again when it fails on the link (the probe server not restarting, the device going
    silent): those come and go with the network to the probe host. Any other failure is the device's answer."""
    for attempt in range(tries):
        try:
            return run(*args, **kwargs)
        except (ConnectionError, TimeoutError):
            if attempt == tries - 1:
                raise


def read_device_settings(host: str, elf: Path, out: Path, offset: int) -> bytes:
    """Boots `elf` so the firmware puts the flash window back in memory-mapped mode, then copies the settings
    sector at flash offset `offset` through JLinkExe on the probe host with the core halted, and lets it run on."""
    with DeviceSession.launch(elf, host, out / "settings-boot") as dz:
        dz.close(park=False)
    addr = UNCACHED_FLASH + offset
    commands = f"connect\\nh\\nsavebin /tmp/dz_settings.bin 0x{addr:x} 0x{SETTINGS_BYTES:x}\\ng\\nexit\\n"
    script = (
        f"{rig.STOP}; printf '{commands}' | timeout 30 JLinkExe -device {rig.DEVICE} -if SWD -speed 4000 "
        "-autoconnect 1 > /tmp/jlinkexe-settings.log 2>&1; base64 -w0 /tmp/dz_settings.bin"
    )
    got = rig.ssh(host, script)
    if got.returncode != 0:
        raise ConnectionError(f"settings read failed: {got.stderr.strip()[-300:]}")
    return base64.b64decode(got.stdout.strip())


def header_card(scripts: list[Path]) -> Path:
    """The card every one of `scripts` names first in its `# card:` header: the rig holds one card at a time."""
    firsts = {(cards.cards(s) or [None])[0] for s in scripts}
    if len(firsts) != 1 or None in firsts:
        raise ValueError(
            f"the flows' headers name {sorted(map(str, firsts))} first; the rig holds one card"
        )
    return cards.resolve(firsts.pop())


def run(
    elf: Path,
    scripts: list[Path],
    out: Path,
    *,
    host: str,
    midi_port: str | None = None,
    settings: bool = False,
    wait: bool = False,
) -> int:
    """Every flow of @scripts on the rig, holding its lock: each leg's snapshots in @out/<leg>/, the rig's artifacts
    under @out/.work/<leg>/, with @settings the rig's settings flash at @out/.work/flash.bin; the number of failed
    legs (every leg, when its settings cannot be read). A rig another run holds raises rig_lock.RigBusy."""
    out, elf = out.resolve(), elf.resolve()
    with rig_lock.hold(host, f"ui_flows {elf.name}", wait):
        return parked_after(host, _run, elf, scripts, out, host, midi_port, settings)


def _run(
    elf: Path,
    scripts: list[Path],
    out: Path,
    host: str,
    midi_port: str | None,
    settings: bool,
) -> int:
    work = out / WORK
    work.mkdir(parents=True, exist_ok=True)
    for d in out.iterdir():
        if d.is_dir() and not d.name.startswith("."):
            shutil.rmtree(d)
    (work / "flash.bin").unlink(missing_ok=True)
    try:
        header_card(scripts)
        if settings:
            offset = settings_offset(elf)
            (work / "flash.bin").write_bytes(
                settings_flash_image(
                    read_device_settings(host, elf, work, offset), offset
                )
            )
    except SCRIPT_FAILURES as exc:
        print(f"UI-FLOWS-ERROR device: {exc}", flush=True)
        _write_results(
            out, {f"{s.stem}@rig": {"status": f"error: {exc}"} for s in scripts}
        )
        return len(scripts)
    label = cards.label(cards.cards(scripts[0])[0])
    buttons = button_table()

    def session(o: Path):
        dz = DeviceSession.launch(elf, host, o)
        # The rig is parked once, after the last flow (parked_after).
        dz.park_on_close = False
        dz.midi_port = midi_port
        return dz

    results: dict[str, dict] = {}
    for script in scripts:
        leg = f"{script.stem}@{label}"
        t0 = time.monotonic()
        try:
            snaps = retried(
                emu.run_flow,
                None,
                None,
                None,
                script,
                work / leg,
                buttons,
                session=session,
                din_out=False,
            )
        except SCRIPT_FAILURES as exc:
            results[leg] = {"status": f"error: {type(exc).__name__}: {exc}"}
        else:
            for name, snap in snaps.items():
                snapshot.write(out / leg, name, snap)
            results[leg] = {
                "status": "ok",
                "wall_s": round(time.monotonic() - t0, 2),
                "snapshots": len(snaps),
            }
        print(f"{leg} {results[leg]['status']}", flush=True)
    _write_results(out, results)
    return sum(r["status"] != "ok" for r in results.values())


def _write_results(out: Path, results: dict[str, dict]) -> None:
    (out / "results.json").write_text(
        json.dumps({"backend": "device", "legs": results}, indent=1) + "\n"
    )
