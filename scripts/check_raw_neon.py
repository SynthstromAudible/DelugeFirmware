#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Ratchet on raw NEON outside Argon: SIMD in the firmware goes through Argon, and Argon grows where it lacks an op.

Counts per C/C++ file under src/, comments excluded:
- an include of arm_neon.h or arm_neon_shim.h;
- a NEON intrinsic call (vaddq_s32(...), vld3_u8(...), vcombine_f32(...), ...);
- a NEON vector type (int32x4_t, uint8x16x3_t, float32x2_t, ...), but not the 32-bit ACLE SIMD32 types (int8x4_t,
  uint8x4_t, int16x2_t, uint16x2_t), which are core-register types fixed_point.cppm uses for the DSP instructions;
- inline asm with a NEON register operand (a "w" constraint: "+w", "=w", "w"), the register barrier Argon's
  Opaque() is for;
- a GCC NEON builtin call (__builtin_neon_...) and a GNU or Clang vector type (vector_size, neon_vector_type).
NEON mnemonics in an asm string with no "w" operand are not counted: such asm cannot take a vector operand, and the
house's NEON assembly lives in .s files.
src/dsp/vector/fixed_point.cppm (whose operations call Argon's neon:: wrappers on the NEON vector types it spells)
and the host's arm_neon.h shim (src/platform/host/compat/arm_neon.h, which maps the header to SIMDe) are exempt;
neon_fm_kernel.s is assembly and is not scanned.

The counts are pinned in scripts/raw_neon_allowlist.txt and may only SHRINK: raw NEON in a file not on the list, a
count above its entry, and an entry with headroom left all fail; rewrite the list with --write after moving code onto
Argon.

Usage:
    scripts/check_raw_neon.py            # check, exit 1 on growth or a stale entry
    scripts/check_raw_neon.py --list     # print every file's count, exit 0
    scripts/check_raw_neon.py --write    # rewrite the allowlist; refuses to raise a count or add a file

Gate raw-neon:
    raw NEON (arm_neon.h includes, NEON intrinsics and builtins, NEON and GNU vector types and NEON-register inline
    asm) outside Argon, vector/fixed_point.cppm and the host's arm_neon.h shim only shrinks: no file's count differs
    from scripts/raw_neon_allowlist.txt (a lower count fails until the list is rewritten), and no new file has any
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

from check_fixed_point_raw import strip_comments

REPO_ROOT = Path(__file__).resolve().parent.parent
ALLOWLIST_PATH = REPO_ROOT / "scripts" / "raw_neon_allowlist.txt"
SCOPE = ("src",)
SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".cppm", ".h", ".hh", ".hpp", ".inc"}
EXEMPT = frozenset(
    {
        "src/dsp/vector/fixed_point.cppm",
        "src/platform/host/compat/arm_neon.h",
    }
)

NEON_INCLUDE = re.compile(r'#\s*include\s*[<"](?:arm_neon\.h|arm_neon_shim\.h)[>"]')
# The name, any infix (_n, _lane, _low, ...) and one or two element types (a reinterpret names both).
NEON_INTRINSIC = re.compile(
    r"(?<![\w.])v[a-z][a-z0-9]*(?:_[a-z][a-z0-9]*)*?(?:_[supf](?:8|16|32|64)){1,2}\s*\("
)
NEON_TYPE = re.compile(
    r"(?<![\w.])(?:u?int|float|poly)(?:8|16|32|64)x(?:2|4|8|16)(?:x[234])?_t\b"
)
# GCC's NEON builtins (what arm_neon.h's intrinsics expand to) and GNU/Clang vector-type attributes.
NEON_BUILTIN = re.compile(r"\b__builtin_neon_\w+\s*\(")
GNU_VECTOR_TYPE = re.compile(r"\b(?:__)?(?:vector_size|neon_vector_type)(?:__)?\s*\(")
ACLE_SIMD32_TYPE = re.compile(r"^(?:u?int8x4_t|u?int16x2_t)$")
# An asm statement's operand list: everything to its closing parenthesis on the statement (no nested parentheses
# beyond the operands' own).
ASM_STATEMENT = re.compile(
    r"\b(?:asm|__asm__|__asm)\s*(?:volatile|__volatile__)?\s*\(((?:[^()]|\([^()]*\))*)\)"
)
W_CONSTRAINT = re.compile(r'"[=+&]*w"')

HEADER = """\
# Raw NEON per file (scripts/check_raw_neon.py): arm_neon.h includes, NEON intrinsics, NEON vector types and
# NEON-register inline asm, outside Argon, src/dsp/vector/fixed_point.cppm and the host's arm_neon.h shim.
#
# Every count may only SHRINK: a count above its entry, raw NEON in a file not on the list, or an entry with headroom
# left fails the check. After moving a file onto Argon, rewrite with
#   scripts/check_raw_neon.py --write
# which refuses to raise a count or add a file; --allow-growth overrides it, for a growth justified in review.
#
# <path> neon=<n>
"""


def count(text: str) -> int:
    """One file's raw NEON sites, comments excluded."""
    code = strip_comments(text)
    sites = len(NEON_INCLUDE.findall(code)) + len(NEON_INTRINSIC.findall(code))
    sites += len(NEON_BUILTIN.findall(code)) + len(GNU_VECTOR_TYPE.findall(code))
    sites += sum(
        1 for m in NEON_TYPE.finditer(code) if not ACLE_SIMD32_TYPE.match(m.group(0))
    )
    sites += sum(
        1 for m in ASM_STATEMENT.finditer(code) if W_CONSTRAINT.search(m.group(1))
    )
    return sites


def tracked_files(root: Path) -> set[str]:
    """The paths git tracks under @p root, relative to it; empty when @p root is not a git work tree."""
    result = subprocess.run(
        ["git", "ls-files", "-z"], cwd=root, capture_output=True, check=False
    )
    return set(result.stdout.decode().split("\0")) if result.returncode == 0 else set()


def scan(root: Path = REPO_ROOT) -> dict[str, int]:
    """Every in-scope file's count, keyed by its path relative to @p root; files with none are left out."""
    counts: dict[str, int] = {}
    tracked = tracked_files(root)
    for scope in SCOPE:
        for path in sorted((root / scope).rglob("*")):
            if not path.is_file() or path.suffix not in SUFFIXES:
                continue
            rel = path.relative_to(root).as_posix()
            # An untracked third_party/ is a cache of fetched vendor headers (Argon itself among them)
            if rel in EXEMPT or (
                "third_party" in path.relative_to(root).parts and rel not in tracked
            ):
                continue
            if sites := count(path.read_text(errors="replace")):
                counts[rel] = sites
    return counts


def load_allowlist(path: Path = ALLOWLIST_PATH) -> dict[str, int]:
    """The recorded counts."""
    if not path.exists():
        return {}
    entries: dict[str, int] = {}
    for line in path.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        name, field = line.split()
        entries[name] = int(field.removeprefix("neon="))
    return entries


def check(
    counts: dict[str, int], allowlist: dict[str, int]
) -> tuple[list[str], list[str]]:
    """The violations, and which of them are stale entries (headroom a --write would take back)."""
    errors, stale = [], []
    for name in sorted(set(counts) | set(allowlist)):
        found, pinned = counts.get(name, 0), allowlist.get(name, 0)
        if found > pinned:
            where = (
                f"allowlist pins {pinned}"
                if name in allowlist
                else "the file is not on the allowlist"
            )
            errors.append(f"{name}: {found} raw NEON site(s), {where}")
        elif found < pinned:
            errors.append(
                f"{name}: {found} raw NEON site(s), allowlist still pins {pinned}: run --write"
            )
            stale.append(name)
    return errors, stale


def grown(counts: dict[str, int], allowlist: dict[str, int]) -> list[str]:
    """The files with a count above their entry (a file not on the list pins zero)."""
    return sorted(
        name for name, found in counts.items() if found > allowlist.get(name, 0)
    )


def write_allowlist(
    path: Path, counts: dict[str, int], previous: dict[str, int], allow_growth: bool
) -> None:
    """Writes @p counts as the allowlist; refuses a count above @p previous unless @p allow_growth."""
    if not allow_growth and (raised := grown(counts, previous)):
        raise ValueError("would raise the raw NEON count of: " + ", ".join(raised))
    path.write_text(
        HEADER + "".join(f"{name} neon={n}\n" for name, n in sorted(counts.items()))
    )


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--list", action="store_true", help="print every file's count")
    parser.add_argument(
        "--write",
        action="store_true",
        help="rewrite the allowlist from the current counts",
    )
    parser.add_argument(
        "--allow-growth",
        action="store_true",
        help="with --write: allow a new file or a higher count",
    )
    args = parser.parse_args()

    counts = scan()
    allowlist = load_allowlist()
    if args.write:
        try:
            write_allowlist(ALLOWLIST_PATH, counts, allowlist, args.allow_growth)
        except ValueError as error:
            print(f"check_raw_neon: {error}", file=sys.stderr)
            return 1
        print(f"Wrote {len(counts)} file(s): {sum(counts.values())} raw NEON site(s).")
        return 0

    if args.list:
        for name, n in sorted(counts.items()):
            print(f"{n:5d}  {name}")
        print(f"{sum(counts.values())} raw NEON site(s) in {len(counts)} file(s)")
        return 0

    errors, _ = check(counts, allowlist)
    for error in errors:
        print(error, file=sys.stderr)
    if grown(counts, allowlist):
        print(
            "Raw NEON grew. Write it with Argon; where Argon lacks the operation, add it to Argon "
            "(src/storage/sample/convert/third_party/argon, pinned in cmake/deps.cmake).",
            file=sys.stderr,
        )
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
