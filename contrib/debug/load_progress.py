"""GDB command `load-progress`: like `load`, but prints progress as it goes.

GDB's own `load` only reports progress to MI frontends, and only per section in the CLI, which is a long silence
on a slow probe (a Black Magic Probe takes 10-20 s for the ~1.9 MB Deluge image). This writes the same sections to
the same load addresses in chunks and prints a progress line after each one.

Usage, from gdb or a CLion connection script (after attaching):
    source contrib/debug/load_progress.py
    load-progress [FILE] [CHUNK_KB]

FILE defaults to the current executable. CHUNK_KB (default 32) sets how often progress is printed; it doesn't
change the packet size GDB uses. Like `load`, this sets the PC to the ELF entry point afterwards.
"""

import struct
import time

import gdb

SHT_NOBITS = 8
SHF_ALLOC = 0x2
PT_LOAD = 1


def loadable_sections(path):
    """Yield (name, load_address, data) for each section GDB's `load` would write, in file order."""
    with open(path, "rb") as f:
        elf = f.read()
    if elf[:4] != b"\x7fELF" or elf[4] != 1 or elf[5] != 1:
        raise gdb.GdbError(f"{path}: not a little-endian ELF32 file")

    (entry, phoff, shoff) = struct.unpack_from("<III", elf, 0x18)
    (phentsize, phnum, shentsize, shnum, shstrndx) = struct.unpack_from(
        "<HHHHH", elf, 0x2A
    )

    segments = []
    for i in range(phnum):
        p_type, p_offset, _vaddr, p_paddr, p_filesz = struct.unpack_from(
            "<IIIII", elf, phoff + i * phentsize
        )
        if p_type == PT_LOAD and p_filesz:
            segments.append((p_offset, p_filesz, p_paddr))

    def section_header(i):
        return struct.unpack_from("<IIIIII", elf, shoff + i * shentsize)

    strtab_offset = section_header(shstrndx)[4]

    sections = []
    for i in range(shnum):
        name_off, sh_type, flags, addr, offset, size = section_header(i)
        if not (flags & SHF_ALLOC) or sh_type == SHT_NOBITS or size == 0:
            continue
        name = elf[
            strtab_offset + name_off : elf.index(b"\0", strtab_offset + name_off)
        ].decode()
        # The load address (LMA) comes from the segment holding the section, as BFD works it out
        lma = addr
        for p_offset, p_filesz, p_paddr in segments:
            if p_offset <= offset < p_offset + p_filesz:
                lma = p_paddr + (offset - p_offset)
                break
        sections.append((name, lma, elf[offset : offset + size]))
    return entry, sections


class LoadProgress(gdb.Command):
    """Load the executable into target memory like `load`, printing progress.
    Usage: load-progress [FILE] [CHUNK_KB]"""

    def __init__(self):
        super().__init__("load-progress", gdb.COMMAND_FILES, gdb.COMPLETE_FILENAME)

    def invoke(self, argument, from_tty):
        args = gdb.string_to_argv(argument)
        path = args[0] if args else gdb.current_progspace().filename
        if not path:
            raise gdb.GdbError("No executable file specified")
        chunk = (int(args[1]) if len(args) > 1 else 32) * 1024

        entry, sections = loadable_sections(path)
        total = sum(len(data) for _, _, data in sections)
        inferior = gdb.selected_inferior()

        sent = 0
        next_percent = 0
        start = time.monotonic()
        for name, lma, data in sections:
            gdb.write(f"Loading section {name}, size {len(data):#x} lma {lma:#010x}\n")
            for offset in range(0, len(data), chunk):
                piece = data[offset : offset + chunk]
                inferior.write_memory(lma + offset, piece)
                sent += len(piece)
                percent = sent * 100 // total
                # Print a line every 5% so the CLion console doesn't flood
                if percent >= next_percent:
                    next_percent = percent - percent % 5 + 5
                    elapsed = time.monotonic() - start
                    rate = sent / elapsed if elapsed else 0
                    eta = (total - sent) / rate if rate else 0
                    gdb.write(
                        f"  {percent:3d}%  {sent // 1024:5d}/{total // 1024} KB  "
                        f"{rate / 1024:6.1f} KB/s  ETA {eta:4.1f} s\n"
                    )
                    gdb.flush()

        elapsed = time.monotonic() - start
        gdb.execute(f"set $pc = {entry:#x}", to_string=True)
        gdb.write(f"Start address {entry:#010x}, load size {total}\n")
        gdb.write(
            f"Transfer rate: {total / 1024 / elapsed:.1f} KB/sec, {elapsed:.1f} s.\n"
        )


LoadProgress()
