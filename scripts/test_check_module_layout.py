# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for check_module_layout.py: which module units it places, and which it refuses.

Gate module-layout-selftest:
    a module's interface sits at the path its name gives, its partitions in the directory beside it, its
    implementation units beside it or under that directory; a partitions directory holds no other module
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import check_module_layout as cml


class Layout(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def plant(self, rel: str, text: str) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def found(self) -> list[str]:
        return cml.violations(self.root, cml.source_files(self.root))

    def test_a_module_with_partitions_implementation_units_and_a_fragment_passes(self):
        self.plant(
            "src/music.cppm", "export module deluge.music;\nexport import :pitch;\n"
        )
        self.plant(
            "src/music/pitch.cppm",
            "module;\n#include <cstdint>\nexport module deluge.music:pitch;\n",
        )
        self.plant(
            "src/music/western/chords.cppm",
            "export module deluge.music:western.chords;\n",
        )
        self.plant("src/music/key.cpp", "module;\nmodule deluge.music;\n")
        self.plant("src/music/western/chords.cpp", "module deluge.music;\n")
        self.assertEqual(self.found(), [])

    def test_a_single_file_module_and_its_implementation_unit_pass(self):
        self.plant(
            "src/serialization/display_version.cppm",
            "export module deluge.serialization.display_version;\n",
        )
        self.plant(
            "src/serialization/display_version.cpp",
            "module deluge.serialization.display_version;\n",
        )
        self.assertEqual(self.found(), [])

    def test_modules_side_by_side_in_a_directory_that_is_no_module_pass(self):
        self.plant("src/midi/wire.cppm", "export module deluge.midi.wire;\n")
        self.plant("src/midi/wire/ump.cppm", "export module deluge.midi.wire:ump;\n")
        self.plant("src/midi/device_id.cppm", "export module deluge.midi.device_id;\n")
        self.assertEqual(self.found(), [])

    def test_files_that_declare_no_module_are_ignored(self):
        self.plant(
            "src/deluge/a.cpp", '#include "a.h"\n// module deluge.x; in a comment\n'
        )
        self.plant("src/b.cpp", "module;\n")
        self.assertEqual(self.found(), [])

    def test_an_interface_inside_its_own_directory_is_refused(self):
        self.plant("src/music/music.cppm", "export module deluge.music;\n")
        self.assertEqual(
            self.found(),
            [
                "src/music/music.cppm: declares deluge.music; it belongs at src/music.cppm"
            ],
        )

    def test_a_partition_elsewhere_is_refused(self):
        self.plant("src/music.cppm", "export module deluge.music;\n")
        self.plant(
            "src/music/chords.cppm", "export module deluge.music:western.chords;\n"
        )
        self.assertEqual(
            self.found(),
            [
                "src/music/chords.cppm: declares deluge.music:western.chords; it belongs at src/music/western/chords.cppm"
            ],
        )

    def test_an_implementation_unit_outside_its_module_is_refused(self):
        self.plant("src/music.cppm", "export module deluge.music;\n")
        self.plant("src/ui/key.cpp", "module deluge.music;\n")
        self.assertEqual(
            self.found(),
            [
                "src/ui/key.cpp: declares deluge.music; it belongs at src/music.cpp or a file under src/music/"
            ],
        )

    def test_a_name_outside_deluge_is_refused(self):
        self.plant("src/music.cppm", "export module music;\n")
        self.assertEqual(
            self.found(),
            [
                "src/music.cppm: declares music; it belongs at a name under `deluge.`, which is src/"
            ],
        )

    def test_an_interface_in_a_cpp_and_an_implementation_unit_in_a_cppm_are_refused(
        self,
    ):
        self.plant("src/a.cpp", "export module deluge.a;\n")
        self.plant("src/b.cppm", "module deluge.b;\n")
        self.assertEqual(
            self.found(),
            [
                "src/a.cpp: declares deluge.a, an interface or partition, which is a .cppm",
                "src/b.cppm: declares `module deluge.b;`, an implementation unit, which is a .cpp",
            ],
        )

    def test_another_module_inside_a_partitions_directory_is_refused(self):
        self.plant("src/music.cppm", "export module deluge.music;\n")
        self.plant("src/music/scales.cppm", "export module deluge.music.scales;\n")
        self.assertEqual(
            self.found(),
            [
                (
                    "src/music/scales.cppm: declares deluge.music.scales inside src/music/, which holds "
                    "deluge.music's partitions; make it a partition of deluge.music or move it out"
                )
            ],
        )


class TheTree(unittest.TestCase):
    def test_the_tree_passes(self):
        self.assertEqual(cml.violations(cml.REPO, cml.source_files(cml.REPO)), [])


if __name__ == "__main__":
    unittest.main()
