# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The log round trip: the fixture's host-form records (host test tree) and its device-form frames (an arm-linux
static build under qemu, decoded by deluge-events) must give the same channel, level, text and fields, record for
record, and every decoded record must be located at its call line in fixture.cpp.

Gate log-round-trip:
    one fixture logging every argument type, hint and named-field form, built with host records and with device
    records (asm into .deluge.sites), renders the same through L1's host sink and through deluge-events, and the
    device image's channel records (.deluge.channels) and name records (.deluge.channel_names) are the fixture's
    channels

Usage: compare.py [--run-ctests]
    --run-ctests builds and runs both halves first (the gate's command).
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
HOST_TREE = ROOT / "build/test-host"
ARM_TREE = ROOT / "build/log-round-trip-arm"
KEYS = ("channel", "level", "text", "fields")

sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts/tasks"))
import deluge_events
import llvm_root


def objcopy() -> str:
    """The llvm-objcopy that goes with the host compilers: DELUGE_LLVM_ROOT's, else PATH's. Any reads the ARM image's
    sections; one that is missing stops the gate, since an empty section would read as missing channel records."""
    tool = llvm_root.host_tool("llvm-objcopy")
    if shutil.which(tool) is None:
        raise SystemExit(
            f"{tool} is not an executable: set DELUGE_LLVM_ROOT or put llvm-objcopy on PATH"
        )
    return tool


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


def fnv1a(name: str) -> int:
    """A channel's hash, as its record carries it (FNV-1a, 32-bit)."""
    h = 0x811C9DC5
    for b in name.encode():
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def channel_hashes(section: bytes) -> list[int]:
    """The hashes of the channel records in a 32-bit image's .deluge.channels: 4-byte hash, 4-byte level address."""
    return [
        int.from_bytes(section[i : i + 4], "little")
        for i in range(0, len(section) - 7, 8)
    ]


def section_bytes(elf: Path, name: str) -> bytes:
    """The contents of section @p name in @p elf; empty when it has none."""
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "section.bin"
        proc = subprocess.run(
            [
                objcopy(),
                "--dump-section",
                f"{name}={out}",
                str(elf),
                str(Path(tmp) / "discard"),
            ],
            capture_output=True,
            check=False,
        )
        return out.read_bytes() if proc.returncode == 0 and out.exists() else b""


def channel_differences(host: list[str], section: bytes) -> list[str]:
    """What differs between the channels the host records log on and the device image's channel records."""
    want = sorted({fnv1a(json.loads(h)["channel"]) for h in host if h.strip()})
    got = sorted(set(channel_hashes(section)))
    if got == want:
        return []
    return [
        f".deluge.channels hashes {[hex(h) for h in got]}, the fixture's channels {[hex(h) for h in want]}"
    ]


def channel_names(section: bytes) -> list[str]:
    """The names in a .deluge.channel_names section: [length u8][name] records, zero bytes between them skipped; a
    record cut short ends them."""
    names: list[str] = []
    i = 0
    while i < len(section):
        n = section[i]
        i += 1
        if n == 0:
            continue
        if i + n > len(section):
            break
        names.append(section[i : i + n].decode())
        i += n
    return names


def name_differences(host: list[str], section: bytes) -> list[str]:
    """What differs between the channels the host records log on and the device image's channel name records."""
    want = sorted({json.loads(h)["channel"] for h in host if h.strip()})
    got = sorted(set(channel_names(section)))
    if got == want:
        return []
    return [f".deluge.channel_names {got}, the fixture's channels {want}"]


def holding(argv: list[str], shared: bool = False) -> list[str]:
    """@p argv holding the host test tree's build lock, as every build of the tree does (dbt's tree_build): exclusive
    to build in it, shared to run what it built (no lock where there is no flock: macOS)."""
    if shutil.which("flock") is None:
        return argv
    return ["flock", *(["-s"] if shared else []), str(HOST_TREE / ".build.lock"), *argv]


def run_ctests() -> None:
    subprocess.run(
        holding(
            [
                "cmake",
                "--build",
                str(HOST_TREE),
                "--config",
                "Debug",
                "--target",
                "log_round_trip_host",
            ]
        ),
        check=True,
    )
    subprocess.run(
        holding(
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
            shared=True,
        ),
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
    found += channel_differences(
        host, section_bytes(ARM_TREE / "log_round_trip_device", ".deluge.channels")
    )
    found += name_differences(
        host, section_bytes(ARM_TREE / "log_round_trip_device", ".deluge.channel_names")
    )
    for line in found:
        print(f"log-round-trip: {line}", file=sys.stderr)
    print(f"log-round-trip: {len(host)} records, {'differ' if found else 'the same'}")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
