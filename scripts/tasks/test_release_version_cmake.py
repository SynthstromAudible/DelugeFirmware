# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for cmake/release_version.cmake: the release version header a project version and RELEASE_TYPE configure."""

from __future__ import annotations

import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MODULE = ROOT / "cmake" / "release_version.cmake"
TEMPLATE = ROOT / "src" / "serialization" / "release_version.h.in"


def configure(version: str | None, release_type: str | None) -> tuple[int, str, str]:
    """Runs the module in script mode; returns its exit code, the generated header (or "") and its stderr."""
    with tempfile.TemporaryDirectory() as tmp:
        output = Path(tmp) / "release_version.h"
        driver = Path(tmp) / "driver.cmake"
        driver.write_text(
            f'include("{MODULE.as_posix()}")\n'
            f'deluge_configure_release_version("{TEMPLATE.as_posix()}" "{output.as_posix()}")\n'
        )
        args = ["cmake"]
        if version is not None:
            args.append(f"-DPROJECT_VERSION={version}")
        if release_type is not None:
            args.append(f"-DRELEASE_TYPE={release_type}")
        result = subprocess.run(
            [*args, "-P", str(driver)], capture_output=True, text=True, check=False
        )
        header = output.read_text() if output.is_file() else ""
        return result.returncode, header, result.stderr


class Configuring(unittest.TestCase):
    def test_a_release_is_c_version_with_no_prerelease(self):
        rc, header, _ = configure("1.2.3", "release")
        self.assertEqual(rc, 0)
        self.assertIn("kReleaseVersion{1, 2, 3}", header)
        self.assertIn('kPrerelease = ""', header)
        self.assertIn("kIsRelease = true", header)
        self.assertIn('"c1.2.3"', header)

    def test_a_prerelease_type_is_its_suffix(self):
        for release_type in ("dev", "nightly", "alpha", "beta", "rc"):
            rc, header, _ = configure("1.2.3", release_type)
            self.assertEqual(rc, 0, release_type)
            self.assertIn(f'kPrerelease = "-{release_type}"', header)
            self.assertIn("kIsRelease = false", header)

    def test_no_release_type_has_no_prerelease_and_is_no_release(self):
        rc, header, _ = configure("1.4.0", None)
        self.assertEqual(rc, 0)
        self.assertIn('kPrerelease = ""', header)
        self.assertIn("kIsRelease = false", header)

    def test_no_project_version_is_0_0_0(self):
        rc, header, _ = configure(None, None)
        self.assertEqual(rc, 0)
        self.assertIn("kReleaseVersion{0, 0, 0}", header)
        self.assertIn('"c0.0.0"', header)

    def test_a_version_that_is_not_three_parts_is_refused(self):
        rc, header, stderr = configure("1.5", "dev")
        self.assertNotEqual(rc, 0)
        self.assertEqual(header, "")
        self.assertIn("1.5", stderr)

    def test_a_release_type_outside_the_list_is_refused(self):
        rc, header, stderr = configure("1.2.3", "experimental-branch")
        self.assertNotEqual(rc, 0)
        self.assertEqual(header, "")
        self.assertIn("experimental-branch", stderr)


if __name__ == "__main__":
    unittest.main()
