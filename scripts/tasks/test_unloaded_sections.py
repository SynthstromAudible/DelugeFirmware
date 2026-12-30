"""Tests of the unloaded-records staging check over a hand-built ELF32."""

import tempfile
import unittest
from pathlib import Path

import unloaded_sections
from test_zero_sections import build_elf

PROGBITS = 1


class UnloadedSections(unittest.TestCase):
    def test_records_placed_as_info_pass(self):
        elf = build_elf(
            [
                (".text", PROGBITS, 0x6, 0x2000_0000, 16),
                (".deluge.sites", PROGBITS, 0, 0, 16),
                (".deluge.channel_names", PROGBITS, 0, 0, 6),
            ],
            [(0x2000_0000, 16, 16)],
        )
        self.assertEqual(unloaded_sections.allocated(elf), [])

    def test_an_orphaned_record_section_is_named(self):
        elf = build_elf(
            [
                (".deluge.sites", PROGBITS, 0, 0, 16),
                (".deluge.channel_names", PROGBITS, 0x2, 0x2000_0010, 6),
            ],
            [(0x2000_0010, 6, 6)],
        )
        self.assertEqual(unloaded_sections.allocated(elf), [".deluge.channel_names"])
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "image.elf"
            path.write_bytes(elf)
            with self.assertRaisesRegex(
                unloaded_sections.LoadedRecords, "channel_names"
            ):
                unloaded_sections.check(path)


if __name__ == "__main__":
    unittest.main()
