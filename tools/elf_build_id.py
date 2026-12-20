#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The GNU build id of an ELF, as lowercase hex: what the event stream's heartbeat names, and what an archive files the
ELF under (`<build id>.elf`, which tools/deluge-events finds through --elf-dir or $DELUGE_ELF_ARCHIVE). Standard
library only, so CI runs it without the toolchain.

Usage: tools/elf_build_id.py ELF   (prints the id; exit 1 when the file has none)
"""

from __future__ import annotations

import struct
import sys
from pathlib import Path

NT_GNU_BUILD_ID = 3
SHT_NOTE = 7


def _notes(data: bytes, offset: int, size: int):
    """The (name, type, descriptor) of each note in the @p size bytes at @p offset."""
    end = min(offset + size, len(data))
    while offset + 12 <= end:
        namesz, descsz, kind = struct.unpack_from("<III", data, offset)
        name_at = offset + 12
        desc_at = name_at + ((namesz + 3) & ~3)
        yield data[name_at : name_at + namesz], kind, data[desc_at : desc_at + descsz]
        offset = desc_at + ((descsz + 3) & ~3)


def build_id(data: bytes) -> str | None:
    """The first GNU build-id note's descriptor in a little-endian ELF, as hex; None when there is none."""
    if len(data) < 52 or data[:4] != b"\x7fELF" or data[5] != 1:
        return None
    wide = data[4] == 2
    if wide:
        if len(data) < 64:
            return None
        (sh_off,) = struct.unpack_from("<Q", data, 0x28)
        sh_entsize, sh_num = struct.unpack_from("<HH", data, 0x3A)
    else:
        (sh_off,) = struct.unpack_from("<I", data, 0x20)
        sh_entsize, sh_num = struct.unpack_from("<HH", data, 0x2E)
    for i in range(sh_num):
        at = sh_off + i * sh_entsize
        if at + sh_entsize > len(data):
            return None
        if wide:
            _, sh_type, _, _, offset, size = struct.unpack_from("<IIQQQQ", data, at)
        else:
            _, sh_type, _, _, offset, size = struct.unpack_from("<IIIIII", data, at)
        if sh_type != SHT_NOTE:
            continue
        for name, kind, desc in _notes(data, offset, size):
            if name.rstrip(b"\0") == b"GNU" and kind == NT_GNU_BUILD_ID:
                return desc.hex()
    return None


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    found = build_id(Path(argv[1]).read_bytes())
    if found is None:
        print(f"elf_build_id: {argv[1]} has no GNU build id", file=sys.stderr)
        return 1
    print(found)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
