# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The log round trip: the fixture's host-form records (host test tree) and its device-form frames (an arm-linux
static build under qemu, decoded by deluge-events) must give the same channel, level, text and fields, record for
record, and every decoded record must be located at its call line in fixture.cpp.

Gate log-round-trip:
    one fixture logging every argument type, hint and named-field form, built with host records and with device
    records (asm into .deluge.sites), renders the same through L1's host sink and through deluge-events

Usage: compare.py [--run-ctests]
    --run-ctests builds and runs both halves first (the gate's command).
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
HOST_TREE = ROOT / "build/test-host"
ARM_TREE = ROOT / "build/log-round-trip-arm"
KEYS = ("channel", "level", "text", "fields")

sys.path.insert(0, str(ROOT / "tools"))
import deluge_events


def call_lines(source: str) -> list[int]:
    """The line of each `fixture::` call in @p source, in order."""
    return [
        i
        for i, line in enumerate(source.splitlines(), 1)
        if line.lstrip().startswith("fixture::")
    ]


def differences(host: list[str], device: list[str], lines: list[int]) -> list[str]:
    """What differs between the host's JSON records and deluge-events' JSON log events (other kinds left out)."""
    host_records = [json.loads(h) for h in host if h.strip()]
    device_records = [
        d
        for d in (json.loads(x) for x in device if x.strip())
        if d.get("kind") == "log"
    ]
    found = []
    if not host_records:
        found.append("no host records: the host half wrote nothing")
    if len(host_records) != len(lines):
        found.append(f"{len(host_records)} host records, {len(lines)} fixture calls")
    if len(host_records) != len(device_records):
        found.append(f"{len(host_records)} host records, {len(device_records)} decoded")
    for i, (h, d) in enumerate(zip(host_records, device_records)):
        want, got = {k: h.get(k) for k in KEYS}, {k: d.get(k) for k in KEYS}
        if want != got:
            found.append(f"record {i}: host {want} decoded {got}")
        where = (Path(d.get("file", "")).name, d.get("line"))
        if i < len(lines) and where != ("fixture.cpp", lines[i]):
            found.append(
                f"record {i}: located at {where[0]} line {where[1]}, not fixture.cpp line {lines[i]}"
            )
    return found


def run_ctests() -> None:
    subprocess.run(
        [
            "cmake",
            "--build",
            str(HOST_TREE),
            "--config",
            "Debug",
            "--target",
            "log_round_trip_host",
        ],
        check=True,
    )
    subprocess.run(
        [
            "ctest",
            "--test-dir",
            str(HOST_TREE),
            "-C",
            "Debug",
            "-R",
            "^log_round_trip_host$",
            "--output-on-failure",
        ],
        check=True,
    )
    subprocess.run(
        [
            "ctest",
            "--test-dir",
            str(ARM_TREE),
            "-R",
            "^log_round_trip_device$",
            "--output-on-failure",
        ],
        check=True,
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--run-ctests", action="store_true")
    args = parser.parse_args(argv)
    if args.run_ctests:
        run_ctests()
    host = (HOST_TREE / "log-round-trip/host.jsonl").read_text().splitlines()
    decoded = subprocess.run(
        [
            str(deluge_events.binary()),
            "--json",
            "--elf",
            str(ARM_TREE / "log_round_trip_device"),
            str(ARM_TREE / "log-round-trip/device.bin"),
        ],
        check=True,
        capture_output=True,
        text=True,
    ).stdout.splitlines()
    found = differences(host, decoded, call_lines((HERE / "fixture.cpp").read_text()))
    for line in found:
        print(f"log-round-trip: {line}", file=sys.stderr)
    print(f"log-round-trip: {len(host)} records, {'differ' if found else 'the same'}")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
