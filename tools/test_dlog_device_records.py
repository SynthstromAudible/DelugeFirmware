# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""dlog's device records: `python3 -m unittest test_dlog_device_records` (from tools/).

Gate dlog-device-records:
    builds src/base/dlog/probe for the device target, at the trace floor, and reads its object's `.deluge.sites`,
    `.deluge.channels` and `.deluge.stats`: each Rust log site's record is DelugeEventsDeviceSite's header, its argument type codes in order, its channel and
    format, and its location tail (file at a 2-byte boundary, line at a 4-byte one); a span's and a stat's records are
    trace sites of their kinds, a stat's accumulator is an empty 32-byte DelugeStat in `.deluge.stats`, and its
    channel's record holds the FNV-1a hash C++ gives the name; built below the trace floor, no stat keeps a record
"""

import json
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROBE = ROOT / "src/base/dlog/probe/src/lib.rs"
TARGET = "armv7a-none-eabihf"
HAS_LOCATION = 1


def llvm_tool(name: str) -> str:
    root = os.environ.get("DELUGE_LLVM_ROOT")
    if root and (Path(root) / "bin" / name).exists():
        return str(Path(root) / "bin" / name)
    found = shutil.which(name)
    if not found:
        raise unittest.SkipTest(f"{name} not found")
    return found


def fnv1a(name: bytes) -> int:
    h = 0x811C9DC5
    for b in name:
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def records(section: bytes) -> list[dict]:
    """The records from offset 0 (an object's section; a linked image's starts at 16)."""
    out = []
    at = 0
    while at + 12 <= len(section):
        _, kind, level, n, cl, fl, flags = struct.unpack_from("<IBBBBHH", section, at)
        p = at + 12
        codes = list(section[p : p + n])
        channel = section[p + n : p + n + cl].decode()
        fmt = section[p + n + cl : p + n + cl + fl].decode()
        end = p + n + cl + fl
        rec = {
            "kind": kind,
            "level": level,
            "codes": codes,
            "channel": channel,
            "format": fmt,
        }
        if flags & HAS_LOCATION:
            end = (end + 1) & ~1
            (file_len,) = struct.unpack_from("<H", section, end)
            rec["file"] = section[end + 2 : end + 2 + file_len].decode()
            end = (end + 2 + file_len + 3) & ~3
            (rec["line"],) = struct.unpack_from("<I", section, end)
            end += 4
        out.append(rec)
        at = (end + 3) & ~3
    return out


def probe_sections(*cargo_args: str) -> tuple[bytes, bytes, bytes]:
    """The probe built for the device with @p cargo_args: its objects' `.deluge.sites`, `.deluge.channels` and
    `.deluge.stats`, each concatenated."""
    build = subprocess.run(
        [
            "cargo",
            "build",
            "-p",
            "dlog-probe",
            "--target",
            TARGET,
            "--message-format=json",
            *cargo_args,
        ],
        cwd=ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    if build.returncode != 0:
        raise AssertionError(build.stderr[-2000:])
    rlib = next(
        f
        for line in build.stdout.splitlines()
        if (msg := json.loads(line)).get("reason") == "compiler-artifact"
        and msg["target"]["name"] == "dlog_probe"
        for f in msg["filenames"]
        if f.endswith(".rlib")
    )
    found = {".deluge.sites": b"", ".deluge.channels": b"", ".deluge.stats": b""}
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([llvm_tool("llvm-ar"), "x", rlib], cwd=tmp, check=True)
        for obj in sorted(Path(tmp).glob("*.o")):
            for name in found:
                dump = Path(tmp) / f"{obj.name}{name}"
                got = subprocess.run(
                    [
                        llvm_tool("llvm-objcopy"),
                        f"--dump-section={name}={dump}",
                        str(obj),
                    ],
                    capture_output=True,
                    check=False,
                )
                if got.returncode == 0:
                    found[name] += dump.read_bytes()
    return found[".deluge.sites"], found[".deluge.channels"], found[".deluge.stats"]


class ProbeRecords(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sites, cls.channels, cls.stats = probe_sections()

    def test_each_site_writes_its_record_with_its_types_in_order(self):
        recs = sorted(records(self.sites), key=lambda r: r["line"])
        self.assertEqual(
            [(r["kind"], r["level"]) for r in recs], [(1, 2), (1, 3), (3, 0), (5, 0)]
        )
        self.assertEqual(
            [r["codes"] for r in recs], [[3, 6], [6, 3, 12], [6], [3, 3, 3, 4]]
        )
        self.assertEqual({r["channel"] for r in recs}, {"probe"})
        self.assertEqual(
            [r["format"] for r in recs],
            ["a={} b={}", "b={} a={count} s={}", "sum {}", "sum"],
        )

    def test_each_record_carries_its_file_and_line(self):
        lines = [
            i
            for i, text in enumerate(PROBE.read_text().splitlines(), 1)
            if "dlog::" in text and "!(" in text
        ]
        recs = records(self.sites)
        self.assertEqual(sorted(r.get("line") for r in recs), lines[-4:])
        for r in recs:
            self.assertTrue(r["file"].endswith("probe/src/lib.rs"), r["file"])
            self.assertFalse(
                r["file"].startswith("/"), "the build remaps paths to the repository"
            )

    def test_a_stat_is_a_device_stat_record_in_its_section(self):
        self.assertEqual(len(self.stats), 32)
        _, _, count, low, high, _, total = struct.unpack("<IIIIIIQ", self.stats)
        self.assertEqual((count, low, high, total), (0, 0xFFFFFFFF, 0, 0))

    def test_the_channel_record_holds_its_names_hash(self):
        self.assertEqual(len(self.channels), 8)
        self.assertEqual(struct.unpack_from("<I", self.channels)[0], fnv1a(b"probe"))


class BelowTheTraceFloor(unittest.TestCase):
    def test_a_stat_site_keeps_no_record(self):
        # The probe's `trace` feature off: dlog at its device default, the debug floor.
        _, _, stats = probe_sections("--no-default-features")
        self.assertEqual(stats, b"")


if __name__ == "__main__":
    unittest.main()
