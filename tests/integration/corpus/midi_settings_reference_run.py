#!/usr/bin/env python3
"""The MIDI settings converter's reference, and next's MIDI settings behaviour, from the firmware.

Gate midi-converter-reference:
    the factory follow map and each follow-file tag's params that tools/deluge-upgrade's settings pass reads
    (tests/golden/midi/converter_reference.json) must be what the firmware holds

tools/deluge-upgrade's settings pass reads the factory follow map and each follow-file tag's params from
tests/golden/midi/converter_reference.json, which the firmware's host build writes (the midi_settings_reference
driver). With no options this checks the committed reference against the firmware: a change to the factory map or the
param names fails here until the reference is re-recorded (./dbt test --update midi-converter-reference).

`./dbt test --update midi-converter-reference` re-records the reference. --record-expected re-records it and also makes the device fixtures in the firmware's own form
(tests/fixtures/midi-settings/devices/source/*.XML read and written back by the device manager) and records, for each
case below, what the app does with those settings (tests/golden/midi/expected/<case>.json). Expected files can only
be recorded on a firmware that still reads the XML: they are next's behaviour, frozen before the XML readers went
(MIDI settings stage 3).
"""

import argparse
import difflib
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import driver
import golden_update

REPO = Path(__file__).resolve().parents[3]
FIXTURES = REPO / "tests/fixtures/midi-settings"
GOLDEN = REPO / "tests/golden/midi"
REFERENCE = GOLDEN / "converter_reference.json"
SCENARIO = "midi_settings_reference"
TIMEOUT = 300

DEVICE_SOURCES = ["din", "usb_zones", "hosted", "all"]

# (case, devices file, follow file, slots file): "-" for none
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


def run(binary: str, args: list) -> driver.Result:
    return driver.run(binary, SCENARIO, [str(a) for a in args], timeout=TIMEOUT)


def fixture(name: str) -> str:
    return "-" if name == "-" else str(FIXTURES / name)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--record-expected",
        action="store_true",
        help="make the device fixtures and record each case's expected behaviour",
    )
    args = parser.parse_args()
    update = golden_update.updating()
    binary = str(driver.default_binary())

    if args.record_expected:
        result = run(binary, ["reference", REFERENCE])
        if result.returncode != 0:
            print(f"MIDI-REFERENCE FAIL reference: {result.stderr.strip()}")
            return 1
        print(f"MIDI-REFERENCE WROTE {REFERENCE.relative_to(REPO)}")
        for name in DEVICE_SOURCES:
            out = FIXTURES / "devices" / f"{name}.XML"
            result = run(
                binary, ["devices", FIXTURES / "devices/source" / f"{name}.XML", out]
            )
            if result.returncode != 0:
                print(f"MIDI-REFERENCE FAIL devices {name}: {result.stderr.strip()}")
                return 1
        (GOLDEN / "expected").mkdir(parents=True, exist_ok=True)
        for case, devices, follow, slots in CASES:
            out = GOLDEN / "expected" / f"{case}.json"
            result = run(
                binary,
                ["expected", fixture(devices), fixture(follow), fixture(slots), out],
            )
            if result.returncode != 0:
                print(f"MIDI-REFERENCE FAIL expected {case}: {result.stderr.strip()}")
                return 1
            print(f"MIDI-REFERENCE WROTE {out.relative_to(REPO)}")
        return 0
    with tempfile.TemporaryDirectory() as scratch:
        fresh = Path(scratch) / "reference.json"
        result = run(binary, ["reference", fresh])
        if result.returncode != 0:
            print(f"MIDI-REFERENCE FAIL reference: {result.stderr.strip()}")
            return 1
        text = fresh.read_text()
    if update:
        golden_update.write_text(REFERENCE, text, str(REFERENCE.relative_to(REPO)))
        print("MIDI-REFERENCE-RESULT failures=0")
        return 0
    now, committed = text.splitlines(), REFERENCE.read_text().splitlines()
    if now != committed:
        diff = list(
            difflib.unified_diff(
                committed, now, "committed", "firmware", n=6, lineterm=""
            )
        )
        print("\n".join(diff[:60]))
        print(
            f"MIDI-REFERENCE FAIL {REFERENCE.relative_to(REPO)} is not what the firmware holds: check why, then "
            "./dbt test --update midi-converter-reference"
        )
        return 1
    print("MIDI-REFERENCE-RESULT failures=0")
    return 0


if __name__ == "__main__":
    sys.exit(main())
