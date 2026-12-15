#!/usr/bin/env python3
"""Run level-3 UI scripts on the real Deluge on the J-Trace rig and compare what its panel shows with delugemu.

Usage:
    tools/device_parity.py --emu-ref ELF --device HARNESS_ELF [--card DIR | --sd IMG] [--host HOST]
                           [--flash FILE] [--out DIR] [-j N] scripts...

The device side boots HARNESS_ELF (a `rig-harness` build: tools/bench_image.py --features rig-harness) once per
script through tools/rig_session.py and drives it in real time; the reference side runs --emu-ref in delugemu, on the
card the scripts' `# card:` header names, or --card/--sd, which must hold what the rig's SD card holds. Both go
through tools/emu_parity.py's script runner and its `differences`: one MATCH/DIFF line per snapshot, and
DIR/report.json mapping each snapshot to its differences.

Settings: unless --flash names a flash image, the rig's own settings sector is read (read only: the core is
halted for the copy, and QSPI is never written) and delugemu starts from it, so a difference in saved settings
does not show as a UI difference. Panel state the device cannot report the same way as delugemu: the pads
during a PIC scroll animation (the PIC moves them itself; tools/rig_session.py records when it scrolled).

MIDI script steps (`note`, `cc`, `midi <hex bytes>`, ...) go to the Deluge's USB-MIDI through `amidi` on the probe
host (--midi-port), and to delugemu's DIN MIDI input.

Exit codes: 0 every snapshot matched (or, with --record-only, every script ran); 1 a snapshot differed or a run
failed; 3 the rig failed; 4 usage, a card that does not image, or a --device image that does not export its
settings offset.

Gate ui-device:
    tests/ui-scripts/device's compared scripts run on the real Deluge on the probe rig and in delugemu on the same
    rig-harness image and the rig's settings, and every snapshot must match

Gate ui-device-record:
    tests/ui-scripts/device's record-only scripts run on the rig and keep its snapshots and debug output (the
    playhead-move timings an ALPHA image prints) for reading by hand
"""

from __future__ import annotations

import argparse
import base64
import concurrent.futures
import json
import os
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))

import device_check
import emu_parity
import rig
import rig_lock
from rig_session import DeviceSession
from ui_flows import cards as ui_script_cards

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
        raise ConnectionError(
            f"device_parity: settings read failed: {got.stderr.strip()[-300:]}"
        )
    return base64.b64decode(got.stdout.strip())


def header_card(scripts: list[Path]) -> Path:
    """The card every one of `scripts` names first in its `# card:` header: the rig holds one card at a time."""
    firsts = {(ui_script_cards.cards(s) or [None])[0] for s in scripts}
    if len(firsts) != 1 or None in firsts:
        raise ValueError(
            f"the scripts' headers name {sorted(map(str, firsts))} first; give --card or --sd"
        )
    return ui_script_cards.resolve(firsts.pop())


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument(
        "--emu-ref", type=Path, help="the image delugemu runs (not with --record-only)"
    )
    ap.add_argument(
        "--device", required=True, type=Path, help="the rig-harness image the rig runs"
    )
    card = ap.add_mutually_exclusive_group()
    card.add_argument(
        "--card",
        type=Path,
        help="SD content directory or card manifest matching the rig's card (default: the scripts' header card)",
    )
    card.add_argument("--sd", type=Path, help="SD image matching the rig's card")
    ap.add_argument(
        "--host",
        default=os.environ.get("DELUGE_PROBE_HOST"),
        help="probe host (ssh destination)",
    )
    ap.add_argument(
        "--flash",
        type=Path,
        help="delugemu's starting flash (default: the rig's settings)",
    )
    ap.add_argument(
        "--delugemu",
        type=Path,
        default=Path(
            os.environ.get("DELUGEMU_ROOT") or Path.home() / "GitHub/delugemu"
        ),
    )
    ap.add_argument(
        "--out", type=Path, default=REPO / ".superpowers/emu-runs/device-latest"
    )
    ap.add_argument("-j", "--jobs", type=int, default=4, help="delugemu runs at once")
    ap.add_argument(
        "--midi-port",
        default=os.environ.get("DELUGE_MIDI_PORT"),
        help="the probe host's ALSA port for the Deluge (amidi -l), for scripts' `midi` steps",
    )
    ap.add_argument(
        "--record-only",
        action="store_true",
        help="run the scripts on the device and keep its snapshots, with no delugemu side (device-only scripts)",
    )
    rig_lock.add_argument(ap)
    ap.add_argument("scripts", nargs="+", type=Path)
    args = ap.parse_args(argv)
    if not args.host:
        print(
            "device_parity: no --host and $DELUGE_PROBE_HOST is unset", file=sys.stderr
        )
        return 4
    if not args.record_only and args.emu_ref is None:
        print("device_parity: --emu-ref, or --record-only", file=sys.stderr)
        return 4
    return rig_lock.guarded(
        args.host,
        f"device_parity {args.device.name}",
        args.wait,
        lambda: parked_after(args.host, run, args),
    )


def run(args: argparse.Namespace) -> int:
    """Runs the scripts on the device (and delugemu); the caller parks the rig afterwards."""
    if not args.record_only and args.card is None and args.sd is None:
        try:
            card = header_card(args.scripts)
        except ValueError as exc:
            print(f"device_parity: {exc}", file=sys.stderr)
            return 4
        if card.suffix == ".img":
            args.sd = card
        else:
            args.card = card
    for name in ("emu_ref", "device", "card", "sd", "flash", "out"):
        if getattr(args, name) is not None:
            setattr(args, name, getattr(args, name).resolve())
    sys.path.insert(0, str(args.delugemu / "pylib"))
    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    buttons = emu_parity.button_table()

    def device(script: Path):
        def session(o: Path):
            dz = DeviceSession.launch(args.device, args.host, o)
            # The rig is parked once, after the last script (parked_after).
            dz.park_on_close = False
            dz.midi_port = args.midi_port
            return dz

        return emu_parity.run_image(
            None,
            None,
            None,
            script,
            out / script.stem / "test",
            buttons,
            session=session,
            # The rig's MIDI is USB; the device has no DIN output to read.
            din_out=False,
        )

    if args.record_only:
        failed = False
        for i, script in enumerate(args.scripts):
            try:
                snaps = retried(device, script)
            except SCRIPT_FAILURES as exc:
                print(f"FAILED {script.stem}: {exc}", flush=True)
                failed = True
                continue
            for name, panels in snaps.items():
                print(
                    f"RECORDED {script.stem}/{name} ({len(panels)} panel(s))",
                    flush=True,
                )
        print(f"device_parity: snapshots in {out}")
        return 1 if failed else 0

    flash = args.flash
    if flash is None:
        try:
            offset = settings_offset(args.device)
        except ValueError as exc:
            print(f"device_parity: {exc}", file=sys.stderr)
            return 4
        try:
            image = settings_flash_image(
                read_device_settings(args.host, args.device, out, offset), offset
            )
        except SCRIPT_FAILURES as exc:
            print(f"device_parity: {exc}", file=sys.stderr)
            return 3
        flash = out / "flash.bin"
        flash.write_bytes(image)

    if args.sd:
        sd, made = args.sd, False
    else:
        try:
            sd, made = emu_parity.sd_image(args.card, out / "card.img", args.delugemu)
        except subprocess.CalledProcessError as exc:
            emu_parity.remove_card(out / "card.img")
            print(
                f"device_parity: card {args.card} did not image: {exc}", file=sys.stderr
            )
            return 4
    try:
        return compare(args, sd, flash, device, buttons)
    finally:
        if made:
            emu_parity.remove_card(sd)


def compare(args: argparse.Namespace, sd: Path, flash: Path, device, buttons) -> int:
    """Runs every script on the device (`device`) and in delugemu on `sd`, and reports the differences."""
    out = args.out

    def reference(script: Path):
        # The device's MIDI is USB, so the reference's DIN output has nothing to compare against.
        return emu_parity.run_image(
            args.emu_ref,
            sd,
            flash,
            script,
            out / script.stem / "ref",
            buttons,
            din_out=False,
        )

    report, failed = {}, False
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        refs = {s: pool.submit(reference, s) for s in args.scripts}
        for i, script in enumerate(args.scripts):
            got = {}
            try:
                got["test"] = retried(device, script)
            except SCRIPT_FAILURES as exc:
                got["test"] = exc
            try:
                got["ref"] = refs[script].result()
            except emu_parity.RUN_FAILURES as exc:
                got["ref"] = exc
            errors = [
                f"{side}: {r}"
                for side, r in got.items()
                if isinstance(r, BaseException)
            ]
            snaps = (
                {"run": errors}
                if errors
                else {
                    name: emu_parity.differences(got["ref"][name], got["test"][name])
                    for name in got["ref"]
                }
            )
            for name, diff in snaps.items():
                report[f"{script.stem}/{name}"] = diff
                status = "MATCH" if not diff else "DIFF"
                print(
                    f"{status:5} {script.stem}/{name}"
                    + ("" if not diff else "  " + "; ".join(diff)),
                    flush=True,
                )
                failed |= bool(diff)
    (out / "report.json").write_text(json.dumps(report, indent=1))
    print(f"device_parity: artifacts in {out}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
