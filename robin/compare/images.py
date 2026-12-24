"""Reads what is in a linked image, to compare two that have the same things at other addresses."""

import bisect
import collections
import re
import struct

from objects import BATCH, NO_BITS, REL, SYMBOLS, text

# What differs in names between any two folders: the hash of a module, which ThinLTO adds to the names of what it makes
# visible to other modules, and the number of a switch table.
GENERATED = re.compile(r"\.llvm\.\d+|(?<=^\.Lswitch\.table\.)(?P<of>.*?)(\.\d+)+$")
# The device's memory, by the first digits of an address: 0x0c000000 is SDRAM, 0x20000000 SRAM.
MEMORIES = {
    0x0C: "SDRAM",
    0x0D: "SDRAM",
    0x0E: "SDRAM",
    0x0F: "SDRAM",
    0x20: "SRAM",
    0x18: "flash",
}
ALLOCATED, UNWIND = (
    2,
    0x70000001,
)  # a flag, and the kind of section that has the functions' unwinding
SECTION, FUNCTION = 3, 2  # kinds of symbols
# Kinds of references, as "ELF for the Arm Architecture" numbers them.
WORDS = {2: "word", 38: "word"}  # R_ARM_ABS32, R_ARM_TARGET1
RELATIVE_WORDS = {
    3: 32,
    41: 32,
    42: 31,
}  # R_ARM_REL32, R_ARM_TARGET2, R_ARM_PREL31, and their bits
CALLS = {10: "thumb call", 30: "thumb jump", 51: "thumb branch", 28: "call", 29: "jump"}
HALVES = {
    43: "low",
    44: "high",
    47: "thumb low",
    48: "thumb high",
}  # of an address, in an instruction
THUNK = re.compile(r"__Thumbv7ABSLongThunk_")
NONE = {0, 40}  # R_ARM_NONE, R_ARM_V4BX


def plain(name):
    """A symbol's name without what differs between any two folders, or in the names of the batches."""
    return BATCH.sub(r"\1batch", GENERATED.sub(lambda match: match["of"] or "", name))


def memory(address):
    return MEMORIES.get(address >> 24, "elsewhere")


def signed(value, bits):
    return value - (1 << bits) if value >> (bits - 1) & 1 else value


class Image:
    """An ELF file of a 32-bit ARM, linked with --emit-relocs."""

    def __init__(self, data):
        assert data[:6] == b"\x7fELF\1\1", "not a 32-bit ELF file"
        self.data = data
        headers, _, _, _, _, size, count, names = struct.unpack_from(
            "<IIHHHHHH", data, 32
        )
        # Each has its name, kind, flags, address, offset, size, link and what it is about.
        self.sections = [
            struct.unpack_from("<10I", data, headers + i * size) for i in range(count)
        ]
        self.names = [
            text(data, self.sections[names][4] + section[0])
            for section in self.sections
        ]
        self.symbols = []  # (name, address, size, kind, section)
        for section in self.sections:
            if section[1] == SYMBOLS:
                for at in range(section[4], section[4] + section[5], 16):
                    name, value, length, info, _, home = struct.unpack_from(
                        "<IIIBBH", data, at
                    )
                    said = text(data, self.sections[section[6]][4] + name)
                    self.symbols.append((said, value, length, info & 15, home))
        named = []
        for name, value, length, kind, home in self.symbols:
            if (
                length
                and kind != SECTION
                and home < count
                and self.sections[home][2] & ALLOCATED
            ):
                named.append(
                    (
                        value & ~1 if kind == FUNCTION else value,
                        length,
                        plain(name),
                        home,
                    )
                )
        self.named = sorted(named)
        self.starts = [row[0] for row in self.named]
        self.references = []  # (address, kind, symbol)
        for section in self.sections:
            if section[1] == REL and self.sections[section[7]][2] & ALLOCATED:
                rows = struct.iter_unpack(
                    "<II", data[section[4] : section[4] + section[5]]
                )
                self.references += ((at, info & 255, info >> 8) for at, info in rows)
        self.references.sort()
        self.referring = [row[0] for row in self.references]
        self.parts = self.find_parts()  # {start: (end, section)}

    def loaded(self):
        """The sections with contents that the device gets."""
        return [
            i
            for i, s in enumerate(self.sections)
            if s[2] & ALLOCATED and s[1] != NO_BITS and s[5]
        ]

    def bytes_at(self, address, size, section):
        """What is in a section at `address`, or None if that is only zeros which the file leaves out."""
        _, kind, _, start, offset, *_ = self.sections[section]
        at = offset + address - start
        return None if kind == NO_BITS else self.data[at : at + size]

    def covering(self, address):
        """The named thing that `address` is in: (its start, size, name, section)."""
        after = bisect.bisect_right(self.starts, address)
        for row in reversed(self.named[max(0, after - 40) : after]):
            if address < row[0] + row[1]:
                return row
        return None

    def find_parts(self):
        """{start: (end, section)} of what has no name but is referred to: tables and some constants."""
        starts = {}
        for address, kind, symbol in self.references:
            if self.symbols[symbol][3] == SECTION or not self.symbols[symbol][0]:
                to = self.target(address, kind)
                if to is not None and not self.covering(to):
                    [home] = [
                        i
                        for i, s in enumerate(self.sections)
                        if s[2] & ALLOCATED and s[3] <= to < s[3] + s[5]
                    ] or [None]
                    if home is not None:
                        starts[to] = home
        ends = sorted(
            {
                *starts,
                *self.starts,
                *(s[3] + s[5] for s in self.sections if s[2] & ALLOCATED),
            }
        )
        return {
            at: (ends[bisect.bisect_right(ends, at)], home)
            for at, home in starts.items()
        }

    def target(self, address, kind):
        """Where the reference to something without a name leads, by its section."""
        [home] = [
            i
            for i, s in enumerate(self.sections)
            if s[2] & ALLOCATED and s[3] <= address < s[3] + s[5]
        ]
        word = int.from_bytes(self.bytes_at(address, 4, home) or b"", "little")
        if kind in WORDS:
            return word
        if kind in RELATIVE_WORDS:
            bits = RELATIVE_WORDS[kind]
            return (address + signed(word & ((1 << bits) - 1), bits)) & 0xFFFFFFFF
        return None

    def place(self, address, deep=0):
        """What is at `address`: a name and an offset, or the contents of what has no name."""
        if row := self.covering(address):
            return row[2], address - row[0]
        if address in self.parts and deep < 3:
            end, home = self.parts[address]
            found, refers = self.contents(address, end - address, home, deep + 1)
            # There may be zeros up to the next thing, for its alignment.
            return ("unnamed", found and found.rstrip(b"\0"), refers)
        # The start or end of something, which linker scripts name.
        same = [
            name
            for name, value, _, kind, _ in self.symbols
            if value == address and kind != SECTION and name
        ]
        return (min(same, default="nothing"), 0)

    def refers(self, address, kind, symbol, found, deep):
        """What the reference at `address` is to. `found` is the bytes there, which lose where that is."""
        name, value, _, sort, _ = self.symbols[symbol]
        named = name if sort != SECTION and name else None
        word = int.from_bytes(found, "little")

        def target(to):
            """The symbol the code names, and how far from it, or what is there."""
            if named is None:
                return self.place(to & 0xFFFFFFFF, deep)
            return plain(named), signed((to - value) & 0xFFFFFFFF, 32)

        if kind in WORDS:
            return bytes(4), (WORDS[kind], *target(word))
        if kind in RELATIVE_WORDS:
            bits = RELATIVE_WORDS[kind]
            low = word & ((1 << bits) - 1)
            return (word >> bits << bits).to_bytes(4, "little"), (
                "relative",
                *target(address + signed(low, bits)),
            )
        if kind in HALVES:
            if "thumb" in HALVES[kind]:
                first, second = word & 0xFFFF, word >> 16
                half = (
                    (first & 15) << 12
                    | (first >> 10 & 1) << 11
                    | (second >> 12 & 7) << 8
                    | second & 0xFF
                )
                rest = (first & ~0x40F) | (second & ~0x70FF) << 16
            else:
                half = (word >> 16 & 15) << 12 | word & 0xFFF
                rest = word & ~0xF0FFF
            assert named, "half an address, of no symbol"
            if "low" in HALVES[kind]:
                off = signed((half - value) & 0xFFFF, 16)
            else:
                # The low half has the offset. It may carry into this one.
                off = signed((half - (value >> 16)) & 0xFFFF, 16)
                off = 0 if off in (-1, 0, 1) else off
            return rest.to_bytes(4, "little"), (HALVES[kind], plain(named), off)
        assert kind in CALLS, f"a reference of the unknown kind {kind}"
        to = self.led_by(address, kind, word)
        if named is None:
            what = self.place(to, deep)
        elif to in (
            value & ~1,
            address + 4,
        ):  # the latter if there is no such function, which is optional
            what = (plain(named),)
        else:
            what = (plain(named), self.beyond(to))
        # The condition is not where it goes to.
        kept = word & 0x3C0 if kind == 51 else word >> 28 << 28 if kind == 29 else 0
        return kept.to_bytes(4, "little"), (CALLS[kind], *what)

    @staticmethod
    def led_by(address, kind, word):
        """Where the call or jump `word` at `address` goes."""
        if "thumb" not in CALLS[kind]:
            half = (
                (word >> 24 & 1) << 1 if word >> 28 == 15 else 0
            )  # a call of Thumb code
            return address + 8 + signed((word & 0xFFFFFF) << 2, 26) + half
        first, second = word & 0xFFFF, word >> 16
        sign, one, two = first >> 10 & 1, second >> 13 & 1, second >> 11 & 1
        if kind == 51:
            high = sign << 20 | two << 19 | one << 18 | (first & 0x3F) << 12
            return address + 4 + signed(high | (second & 0x7FF) << 1, 21)
        high = (
            sign << 24
            | (one ^ sign ^ 1) << 23
            | (two ^ sign ^ 1) << 22
            | (first & 0x3FF) << 12
        )
        start = (
            address + 4 if second >> 12 & 1 or kind == 30 else address + 4 & ~3
        )  # the latter for ARM code
        return start + signed(high | (second & 0x7FF) << 1, 25)

    def beyond(self, address):
        """What is at `address`, or what the thunk there leads to."""
        row = self.covering(address)
        if row and THUNK.match(row[2]) and row[0] == address:
            return "by a thunk", self.place(self.led_to(address, row[3]))
        return self.place(address)

    def contents(self, address, size, section, deep=0):
        """The bytes there without addresses, and what they refer to."""
        found = self.bytes_at(address, size, section)
        if found is None:
            return None, ()
        found, refers = bytearray(found), []
        at = bisect.bisect_left(self.referring, address)
        while at < len(self.references) and self.referring[at] < address + size:
            where, kind, symbol = self.references[at]
            at += 1
            if kind not in NONE:
                off = where - address
                assert off + 4 <= size, (
                    f"a reference at {where:#x} leaves what it is in"
                )
                found[off : off + 4], what = self.refers(
                    where, kind, symbol, found[off : off + 4], deep
                )
                refers.append((off, *what))
        return bytes(found), tuple(refers)

    def things(self):
        """How often there is each (name, size, memory, contents, what they refer to)."""
        found = collections.Counter()
        for address, size, name, section in self.named:
            if THUNK.match(name):
                what = (b"", (self.place(self.led_to(address, section)),))
            else:
                what = self.contents(address, size, section)
            found[name, size, memory(address), *what] += 1
        for address in self.parts:
            _, *what = self.place(address)
            found["unnamed", 0, memory(address), *what] += 1
        return found

    def led_to(self, address, section):
        """Where a thunk leads, which the linker made without references: two halves of an address, and a jump."""
        words = struct.unpack("<4H", self.bytes_at(address, 8, section))
        low, high = (
            (first & 15) << 12
            | (first >> 10 & 1) << 11
            | (second >> 12 & 7) << 8
            | second & 0xFF
            for first, second in (words[:2], words[2:])
        )
        return (high << 16 | low) & ~1

    def unwinding(self):
        """How often there is each (function, how to unwind it)."""
        found, tables = [], []
        for i, (_, kind, _, start, offset, size, *_) in enumerate(self.sections):
            if kind == UNWIND:
                for at in range(0, size, 8):
                    first, second = struct.unpack_from("<II", self.data, offset + at)
                    function = start + at + signed(first & 0x7FFFFFFF, 31)
                    table = None
                    if second != 1 and not second >> 31:
                        table = start + at + 4 + signed(second & 0x7FFFFFFF, 31)
                        tables.append(table)
                    found.append((function & ~1, second, table))
        tables = sorted(set(tables))
        rows = collections.Counter()
        for function, inline, table in found:
            what = inline
            if table is not None:
                # It goes on to the next one, or to the end of its section.
                [home] = [
                    i
                    for i in self.loaded()
                    if 0 <= table - self.sections[i][3] < self.sections[i][5]
                ]
                end = self.sections[home][3] + self.sections[home][5]
                after = bisect.bisect_right(tables, table)
                size = min([end, *tables[after : after + 1]]) - table
                what = self.contents(table, size, home) if size < 1 << 16 else None
            rows[self.place(function), what] += 1
        return rows

    def rest(self):
        """How often there is each piece that nothing names or refers to, by its section: assembly, mostly.

        Without the zeros and traps that fill the space between things, and without the hash of the image."""
        rows = collections.defaultdict(list)
        for start, size, _, home in self.named:
            rows[home].append((start, start + size))
        for start, (end, home) in self.parts.items():
            rows[home].append((start, end))
        found = collections.Counter()
        for i in self.loaded():
            _, kind, _, at, _, size, *_ = self.sections[i]
            if kind == UNWIND or self.names[i] == ".note.gnu.build-id":
                continue
            for start, end in [*sorted(rows[i]), (at + size, at + size)]:
                if start > at:
                    what, refers = self.contents(at, start - at, i)
                    if what.strip(b"\0\xd4") or refers:
                        found[self.names[i], what.strip(b"\0\xd4"), refers] += 1
                at = max(at, end)
        return found
