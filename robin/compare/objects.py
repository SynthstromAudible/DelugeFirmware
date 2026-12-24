"""Reads what the compiler made for one source, to compare the objects of two builds."""

import re
import struct

ALLOCATED = 2
SYMBOLS, NO_BITS, REL = 2, 8, 9


# The function that initializes the globals of a batch is called after the batch's own file, which each build names itself.
BATCH = re.compile(r"(_GLOBAL__sub_I_)[\w.]*unity_\d+[\w.]*")


def text(data, at):
    return BATCH.sub(r"\1batch", data[at : data.index(b"\0", at)].decode())


def contents(data):
    """What of an object file goes into a program: [(section, its size, its bytes, what they refer to)], sorted.

    Only for 32-bit ARM. Leaves out the debug information, which has the paths of the build's folders."""
    assert data[:6] == b"\x7fELF\1\1", "not a 32-bit object file"
    headers, _, _, _, _, size, count, names = struct.unpack_from("<IIHHHHHH", data, 32)
    sections = [
        struct.unpack_from("<10I", data, headers + i * size) for i in range(count)
    ]
    called = [text(data, sections[names][4] + section[0]) for section in sections]
    symbols = []
    for kind, offset, length, link in ((s[1], s[4], s[5], s[6]) for s in sections):
        if kind == SYMBOLS:
            for at in range(offset, offset + length, 16):
                name, value, _, info, _, home = struct.unpack_from("<IIIBBH", data, at)
                local = info & 15 == 3 or not name  # a section, or a place in one
                symbols.append(
                    f"{called[home]}+{value}"
                    if local
                    else text(data, sections[link][4] + name)
                )
    refers = {}
    for kind, offset, length, _, target in (
        (s[1], s[4], s[5], s[6], s[7]) for s in sections
    ):
        if kind == REL:
            rows = (
                struct.unpack_from("<II", data, at)
                for at in range(offset, offset + length, 8)
            )
            refers[target] = tuple(
                (at, info & 255, symbols[info >> 8]) for at, info in rows
            )
    return sorted(
        (
            called[i],
            s[5],
            b"" if s[1] == NO_BITS else data[s[4] : s[4] + s[5]],
            refers.get(i, ()),
        )
        for i, s in enumerate(sections)
        if s[2] & ALLOCATED
    )
