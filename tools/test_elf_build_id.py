# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""elf_build_id: `python3 -m unittest test_elf_build_id` (from tools/).

Gate elf-build-id:
    the build id CI files a firmware ELF under is read from its GNU note, in 32- and 64-bit little-endian files, past
    notes of other kinds, and a file without one has none
"""

import struct
import unittest

import elf_build_id


def note(name: bytes, kind: int, desc: bytes) -> bytes:
    def pad(b):
        return b + bytes(-len(b) % 4)

    return struct.pack("<III", len(name), len(desc), kind) + pad(name) + pad(desc)


def elf(notes: bytes, wide: bool = False) -> bytes:
    """An ELF holding @p notes in a SHT_NOTE section, then a string table: a null section header and those two."""
    shstr = b"\0.note\0.shstrtab\0"
    ehsize, shentsize = (64, 64) if wide else (52, 40)
    note_off = ehsize
    shstr_off = note_off + len(notes)
    sh_off = shstr_off + len(shstr)
    ident = b"\x7fELF" + bytes([2 if wide else 1, 1, 1]) + bytes(9)
    if wide:
        header = ident + struct.pack(
            "<HHIQQQIHHHHHH", 2, 62, 1, 0, 0, sh_off, 0, ehsize, 0, 0, shentsize, 3, 2
        )
        sections = [
            struct.pack("<IIQQQQIIQQ", 1, 7, 2, 0, note_off, len(notes), 0, 0, 4, 0),
            struct.pack("<IIQQQQIIQQ", 7, 3, 0, 0, shstr_off, len(shstr), 0, 0, 1, 0),
        ]
    else:
        header = ident + struct.pack(
            "<HHIIIIIHHHHHH", 2, 40, 1, 0, 0, sh_off, 0, ehsize, 0, 0, shentsize, 3, 2
        )
        sections = [
            struct.pack("<IIIIIIIIII", 1, 7, 2, 0, note_off, len(notes), 0, 0, 4, 0),
            struct.pack("<IIIIIIIIII", 7, 3, 0, 0, shstr_off, len(shstr), 0, 0, 1, 0),
        ]
    return header + notes + shstr + bytes(shentsize) + b"".join(sections)


class BuildId(unittest.TestCase):
    def test_reads_the_gnu_note(self):
        data = elf(note(b"GNU\0", 3, bytes([0xAB, 0x01, 0x02])))
        self.assertEqual(elf_build_id.build_id(data), "ab0102")

    def test_reads_a_64_bit_file(self):
        data = elf(note(b"GNU\0", 3, bytes(range(20))), wide=True)
        self.assertEqual(elf_build_id.build_id(data), bytes(range(20)).hex())

    def test_skips_notes_of_another_kind_or_owner(self):
        notes = (
            note(b"GNU\0", 1, b"\0\0\0\0")
            + note(b"Go\0", 3, b"zz")
            + note(b"GNU\0", 3, b"\x5a")
        )
        self.assertEqual(elf_build_id.build_id(elf(notes)), "5a")

    def test_a_file_without_a_note_has_none(self):
        self.assertIsNone(elf_build_id.build_id(elf(note(b"GNU\0", 1, b"\0\0\0\0"))))
        self.assertIsNone(elf_build_id.build_id(b"\x7fELF" + bytes(60)))
        self.assertIsNone(elf_build_id.build_id(b"not an elf"))


if __name__ == "__main__":
    unittest.main()
