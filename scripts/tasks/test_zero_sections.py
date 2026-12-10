"""Tests of the zero-section staging check over a hand-built ELF32."""

import struct
import tempfile
import unittest
from pathlib import Path

import zero_sections


def build_elf(sections, loads) -> bytes:
    """A little-endian ELF32 with @p sections ((name, type, flags, address, size)) and PT_LOADs
    ((vaddr, filesz, memsz)); the section headers follow the program headers, the names last."""
    names = b"\0" + b"".join(n.encode() + b"\0" for n, *_ in sections) + b".shstrtab\0"
    phoff = 52
    shoff = phoff + 32 * len(loads)
    stroff = shoff + 40 * (len(sections) + 2)
    header = bytearray(52)
    header[:4] = b"\x7fELF"
    struct.pack_into("<I", header, 0x1C, phoff)
    struct.pack_into("<I", header, 0x20, shoff)
    struct.pack_into(
        "<HHHHHH",
        header,
        0x28,
        52,
        32,
        len(loads),
        40,
        len(sections) + 2,
        len(sections) + 1,
    )
    out = bytearray(header)
    for vaddr, filesz, memsz in loads:
        out += struct.pack(
            "<IIIIIIII",
            zero_sections.PT_LOAD,
            0,
            vaddr,
            vaddr,
            filesz,
            memsz,
            6,
            0x10000,
        )
    out += bytes(40)
    at = 1
    for _, kind, flags, address, size in sections:
        out += struct.pack("<IIIIIIIIII", at, kind, flags, address, 0, size, 0, 0, 1, 0)
        at = names.index(b"\0", at) + 1
    out += struct.pack(
        "<IIIIIIIIII",
        names.index(b".shstrtab"),
        3,
        0,
        0,
        stroff,
        len(names),
        0,
        0,
        1,
        0,
    )
    return bytes(out) + names


PROGBITS = 1
NOBITS = zero_sections.SHT_NOBITS
ALLOC_WRITE = zero_sections.SHF_ALLOC | 1


class FiledBssTests(unittest.TestCase):
    def staged(self, kind, load_a_filesz):
        sections = [
            (".sdram_bss", kind, ALLOC_WRITE, 0x0C000000, 0x100),
            (".sdram_init", PROGBITS, ALLOC_WRITE, 0x0C000100, 0x40),
        ]
        loads = [(0x0C000000, load_a_filesz, 0x100), (0x0C000100, 0x40, 0x40)]
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        elf = Path(directory.name) / "x.elf"
        elf.write_bytes(build_elf(sections, loads))
        return elf

    def filesizes(self, elf):
        _, segments = zero_sections._tables(elf.read_bytes())
        return [filesz for _, _, _, filesz, _ in segments]

    def test_a_cleared_section_makes_its_bss_only_segment_have_no_file_bytes(self):
        elf = self.staged(PROGBITS, 0x100)
        zero_sections._make_nobits(elf, [".sdram_bss"])
        self.assertEqual(self.filesizes(elf), [0, 0x40])

    def test_a_segment_that_also_holds_loaded_bytes_keeps_its_file_size(self):
        elf = self.staged(PROGBITS, 0x140)
        _, segments = zero_sections._tables(elf.read_bytes())
        data = bytearray(elf.read_bytes())
        struct.pack_into("<I", data, segments[0][0] + 20, 0x140)
        elf.write_bytes(bytes(data))
        zero_sections._make_nobits(elf, [".sdram_bss"])
        self.assertEqual(self.filesizes(elf)[0], 0x140)

    def test_the_guard_names_a_bss_only_segment_with_file_bytes(self):
        elf = self.staged(NOBITS, 0x100)
        with self.assertRaises(zero_sections.FiledBss):
            zero_sections.check_no_filed_bss(elf)

    def test_the_guard_passes_when_that_segment_has_no_file_bytes(self):
        zero_sections.check_no_filed_bss(self.staged(NOBITS, 0))


if __name__ == "__main__":
    unittest.main()
