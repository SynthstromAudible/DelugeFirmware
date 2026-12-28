"""Checks, after the link, that the records the event stream's host reads from the ELF alone are never loaded.

The call-site records (`.deluge.sites`) and the channel name records (`.deluge.channel_names`) are placed `(INFO)` at
address 0 by deluge-sdk's link fragments (deluge_events_sites.x, deluge_events_channel_names.x), which
`deluge_events.x` includes. An image linked without a fragment's placement gets the section as an orphan, allocated
into a loadable segment, where it costs flash and RAM for bytes the device never reads.
"""

import struct
from pathlib import Path

UNLOADED = (".deluge.sites", ".deluge.channel_names")
SHF_ALLOC = 0x2


class LoadedRecords(Exception):
    """A record section the device never reads is allocated."""


def allocated(data: bytes) -> list[str]:
    """The UNLOADED sections of the little-endian ELF32 @p data that are allocated."""
    shoff = struct.unpack_from("<I", data, 0x20)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    sections = [
        struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)
    ]
    strtab = sections[shstrndx][4]

    def name(offset: int) -> str:
        start = strtab + offset
        return data[start : data.index(b"\0", start)].decode()

    return [name(s[0]) for s in sections if name(s[0]) in UNLOADED and s[2] & SHF_ALLOC]


def check(elf: Path) -> None:
    """Raises LoadedRecords naming every section of @p elf that should not be loaded and is."""
    if found := allocated(elf.read_bytes()):
        raise LoadedRecords(
            f"{elf}: {', '.join(found)} allocated: link deluge-sdk's deluge_events.x, which places them unloaded"
        )
