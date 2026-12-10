"""Checks, after the link, that the zero-initialised sections the boot clears hold only zero-initialised objects.

`.sdram_bss` and `.frunk_bss` (src/platform/device/linker/sdram_sections.x) take the objects placed with PLACE_SDRAM_BSS
and PLACE_INTERNAL_FRUNK, and the boot zeroes them (src/platform/device/src/boot_mem.rs). An object whose constructor
the compiler evaluates at build time gets a non-zero initial value in its object file instead of a constructor run at
boot; in a section the boot zeroes, that value is lost and the object starts as zeros. The linker script keeps these
sections' content (they are not NOLOAD), so this reads it, names the objects whose bytes are not zero (they belong in
PLACE_SDRAM_DATA, whose content the boot copies in), and then makes the sections NOBITS, as the image has them. A
loadable segment that holds only NOBITS sections then has no file bytes either: the image's segments carry only bytes
the image defines.
"""

import struct
import subprocess
import tempfile
from pathlib import Path

ZERO_SECTIONS = (".sdram_bss", ".frunk_bss")
SHT_NOBITS = 8


class ZeroSectionError(Exception):
    """The zero-initialised sections do not end up as the image needs them."""


class NonZeroObjects(ZeroSectionError):
    """A zero-initialised section holds objects with a non-zero initial value."""


class FiledBss(ZeroSectionError):
    """A loadable segment made only of NOBITS sections still has file bytes."""


def _sections(readelf: Path, elf: Path) -> dict[str, tuple[str, int, int]]:
    """Each section's type, address and size, by name."""
    out = subprocess.run(
        [str(readelf), "-SW", str(elf)], check=True, capture_output=True, text=True
    ).stdout
    found = {}
    for line in out.splitlines():
        line = line.replace("[ ", "[")
        fields = line.split()
        if len(fields) > 5 and fields[0].startswith("[") and fields[1] in ZERO_SECTIONS:
            found[fields[1]] = (fields[2], int(fields[3], 16), int(fields[5], 16))
    return found


def _symbols(nm: Path, elf: Path) -> list[tuple[int, int, str]]:
    """The ELF's sized symbols: (address, size, demangled name)."""
    out = subprocess.run(
        [str(nm), "-S", "-C", str(elf)], check=True, capture_output=True, text=True
    ).stdout
    symbols = []
    for line in out.splitlines():
        fields = line.split(maxsplit=3)
        if len(fields) == 4:
            symbols.append((int(fields[0], 16), int(fields[1], 16), fields[3]))
    return symbols


PT_LOAD = 1
SHF_ALLOC = 2


def _tables(data: bytes | bytearray):
    """The ELF32 file's section headers as (header offset, type, flags, address, size) and its program headers as
    (header offset, type, vaddr, filesz, memsz)."""
    (phoff,) = struct.unpack_from("<I", data, 0x1C)
    (shoff,) = struct.unpack_from("<I", data, 0x20)
    phentsize, phnum, shentsize, shnum = struct.unpack_from("<HHHH", data, 0x2A)
    sections = []
    for i in range(shnum):
        at = shoff + i * shentsize
        kind, flags, address, _, size = struct.unpack_from("<IIIII", data, at + 4)
        sections.append((at, kind, flags, address, size))
    segments = []
    for i in range(phnum):
        at = phoff + i * phentsize
        kind, _, vaddr, _, filesz, memsz = struct.unpack_from("<IIIIII", data, at)
        segments.append((at, kind, vaddr, filesz, memsz))
    return sections, segments


def _bss_only_loads(data: bytes | bytearray) -> list[int]:
    """The header offsets of the PT_LOADs that have file bytes and whose allocated sections are all NOBITS."""
    sections, segments = _tables(data)
    found = []
    for at, kind, vaddr, filesz, memsz in segments:
        if kind != PT_LOAD or not filesz:
            continue
        inside = [
            k
            for _, k, flags, address, size in sections
            if flags & SHF_ALLOC and size and vaddr <= address < vaddr + memsz
        ]
        if inside and all(k == SHT_NOBITS for k in inside):
            found.append(at)
    return found


def _make_nobits(elf: Path, names: list[str]) -> None:
    """Sets the ELF32 section type of each of @p names to SHT_NOBITS, in place (objcopy has no option for it), and
    the file size of each loadable segment that is then only NOBITS sections to 0."""
    data = bytearray(elf.read_bytes())
    (shoff,) = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    (strtab_offset,) = struct.unpack_from(
        "<I", data, shoff + shstrndx * shentsize + 0x10
    )
    for i in range(shnum):
        header = shoff + i * shentsize
        (name_offset,) = struct.unpack_from("<I", data, header)
        end = data.index(0, strtab_offset + name_offset)
        if data[strtab_offset + name_offset : end].decode() in names:
            struct.pack_into("<I", data, header + 4, SHT_NOBITS)
    for at in _bss_only_loads(data):
        struct.pack_into("<I", data, at + 16, 0)
    elf.write_bytes(bytes(data))


def check_no_filed_bss(elf: Path) -> None:
    """Raises FiledBss when a PT_LOAD of @p elf holds only NOBITS sections yet has file bytes."""
    data = elf.read_bytes()
    if _bss_only_loads(data):
        raise FiledBss(
            f"{elf}: a loadable segment made only of NOBITS sections has file bytes"
        )


def check(elf: Path, readelf: Path, objcopy: Path, nm: Path) -> None:
    """Raises NonZeroObjects naming every object in a zero-initialised section that has non-zero bytes; else makes the
    sections NOBITS, in place, with their bss-only segments' file size 0. Raises FiledBss if a segment of only NOBITS
    sections still has file bytes afterwards."""
    problems = []
    to_clear = []
    for name, (kind, address, size) in _sections(readelf, elf).items():
        if kind == "NOBITS":
            continue
        to_clear.append(name)
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "section.bin"
            subprocess.run(
                [
                    str(objcopy),
                    "-O",
                    "binary",
                    f"--only-section={name}",
                    str(elf),
                    str(out),
                ],
                check=True,
            )
            content = out.read_bytes()
        if not any(content):
            continue
        named = set()
        for sym_address, sym_size, sym_name in _symbols(nm, elf):
            start = sym_address - address
            if 0 <= start < size and any(content[start : start + sym_size]):
                named.add(sym_name)
        problems.append(
            f"{name}: "
            + (", ".join(sorted(named)) if named else "(no symbol covers the bytes)")
        )
    if problems:
        raise NonZeroObjects(
            "objects with a non-zero initial value in a section the boot zeroes; place them with "
            "PLACE_SDRAM_DATA:\n  " + "\n  ".join(problems)
        )
    if to_clear:
        _make_nobits(elf, to_clear)
    check_no_filed_bss(elf)
