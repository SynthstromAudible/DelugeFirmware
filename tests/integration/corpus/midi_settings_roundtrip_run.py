#!/usr/bin/env python3
"""The MIDI settings conversion round trip: what the app does with a converted card is what next did with its XML.

Gate midi-settings-roundtrip:
    for every fixture card (tests/fixtures/midi-settings), the SETTINGS/MIDI tools/deluge-upgrade writes, decoded by
    the firmware's codecs, with the card's flash command slots imported and the store applied, must make the app do
    what next's XML readers made it do (tests/golden/midi/expected/<case>.json, recorded on next before the readers
    went); where a golden was set by hand to what the conversion fixes, its "fixed" key says so

Each case is a card: a MIDIDevices.XML, a MIDIFollow.XML and the command slots flash held (each may be absent).
"""

import difflib
import json
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import driver

REPO = Path(__file__).resolve().parents[3]
FIXTURES = REPO / "tests/fixtures/midi-settings"
EXPECTED = REPO / "tests/golden/midi/expected"
UPGRADER = REPO / "tools/deluge-upgrade"
SCENARIO = "midi_settings_reference"
TIMEOUT = 300

# (case, devices XML, follow XML, slots), each relative to FIXTURES or "-" for none.
CASES = [
    ("defaults", "-", "follow/defaults.XML", "-"),
    ("custom_mappings", "-", "follow/custom_mappings.XML", "-"),
    ("channels", "devices/all.XML", "follow/channels.XML", "slots/learned.json"),
    ("upper_zone", "-", "follow/upper_zone.XML", "-"),
    ("devices_din", "devices/din.XML", "-", "-"),
    ("devices_usb_zones", "devices/usb_zones.XML", "-", "-"),
    ("devices_hosted", "devices/hosted.XML", "-", "-"),
    ("learned", "devices/all.XML", "-", "slots/learned.json"),
]


def upgrader() -> Path:
    """Builds tools/deluge-upgrade and returns its binary, wherever cargo put it (dbt points CARGO_TARGET_DIR at the
    build tree, so it is not always the crate's own target/)."""
    built = subprocess.run(
        [
            "cargo",
            "build",
            "--quiet",
            "--message-format=json",
            "--manifest-path",
            str(UPGRADER / "Cargo.toml"),
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    for line in built.stdout.splitlines():
        message = json.loads(line)
        if (
            message.get("reason") == "compiler-artifact"
            and message.get("executable")
            and message["target"]["name"] == "deluge-upgrade"
        ):
            return Path(message["executable"])
    raise SystemExit("deluge-upgrade: cargo built no deluge-upgrade binary")


def lines(document) -> list[str]:
    return json.dumps(document, indent=1, sort_keys=True).splitlines()


def run_case(binary: str, convert: Path, case, scratch: Path) -> list[str]:
    name, devices, follow, slots = case
    card = scratch / name
    (card / "SETTINGS").mkdir(parents=True)
    for source, target in ((devices, "MIDIDevices.XML"), (follow, "MIDIFollow.XML")):
        if source != "-":
            (card / "SETTINGS" / target).write_bytes((FIXTURES / source).read_bytes())
    converted = subprocess.run(
        [str(convert), str(card), "--out", str(scratch / f"{name}-songs")],
        capture_output=True,
        text=True,
        check=False,
    )
    if converted.returncode != 0:
        return [f"deluge-upgrade failed: {converted.stderr.strip()}"]
    out = scratch / f"{name}.json"
    slots_arg = "-" if slots == "-" else str(FIXTURES / slots)
    result = driver.run(
        binary,
        SCENARIO,
        ["roundtrip", str(card / "SETTINGS/MIDI"), slots_arg, str(out)],
        timeout=TIMEOUT,
    )
    if result.returncode != 0:
        return [f"the driver failed: {result.stderr.strip()}"]
    expected = json.loads((EXPECTED / f"{name}.json").read_text())
    expected.pop(
        "fixed", None
    )  # the note on a value set by hand, not something the app does
    now = json.loads(out.read_text())
    if now == expected:
        return []
    return list(
        difflib.unified_diff(
            lines(expected), lines(now), "next", "converted", n=3, lineterm=""
        )
    )


def main() -> int:
    binary = str(driver.default_binary())
    convert = upgrader()
    failures = 0
    with tempfile.TemporaryDirectory() as scratch:
        for case in CASES:
            differences = run_case(binary, convert, case, Path(scratch))
            if differences:
                failures += 1
                print(f"MIDI-ROUNDTRIP FAIL {case[0]}")
                print("\n".join(differences[:80]))
            else:
                print(f"MIDI-ROUNDTRIP OK {case[0]}")
    print(f"MIDI-ROUNDTRIP-RESULT failures={failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
