"""A flow: a UI script (tests/harness/ui_script.cpp's form), as every backend reads it."""

from __future__ import annotations

import re
from pathlib import Path

from ui_flows import REPO

BUTTON_TABLE = REPO / "tests/harness/level3/host_script_tables.c"

# Firmware encoder index by script role: tests/harness/level3/host_script_tables.c's k_encoder_roles.
ENCODER_ROLES = ["Vertical", "Horizontal", "Tempo", "Select", "GoldUpper", "GoldLower"]

# Script steps that send MIDI, and their DIN status byte; channels are 1..16.
MIDI_STATUS = {"note": 0x90, "noteoff": 0x80, "cc": 0xB0, "pc": 0xC0, "bend": 0xE0}


def midi_bytes(cmd: str, args: list[str]) -> bytes:
    """The message a MIDI step sends: `midi HEX...` as written, `note CH NOTE VEL`, `noteoff CH NOTE`,
    `cc CH NUMBER VALUE`, `pc CH PROGRAM`, `bend CH VALUE14` (0..16383, 8192 centred)."""
    if cmd == "midi":
        return bytes.fromhex("".join(args))
    channel, *values = (int(a) for a in args)
    if not 1 <= channel <= 16:
        raise ValueError(f"`{cmd}`: channel {channel} is not 1..16")
    if cmd == "noteoff":
        values = [*values, 0]
    elif cmd == "bend":
        if not 0 <= values[0] <= 16383:
            raise ValueError(f"`bend`: {values[0]} is not 0..16383")
        values = [values[0] & 0x7F, values[0] >> 7]
    # A data byte above 127 would be read as a status byte and garble every message after it.
    if any(not 0 <= v <= 127 for v in values):
        raise ValueError(f"`{cmd}`: a data byte of {values} is not 0..127")
    return bytes([MIDI_STATUS[cmd] | (channel - 1), *values])


def button_table() -> dict[str, tuple[int, int]]:
    """The level-3 harness's button names and matrix coordinates, read from its own C table."""
    text = BUTTON_TABLE.read_text()
    return {
        m[1]: (int(m[2]), int(m[3]))
        for m in re.finditer(r'\{"(\w+)",\s*(\d+),\s*(\d+)\}', text)
    }


def parse_script(path: Path) -> list[tuple[int, str, list[str]]]:
    """`<at_ms> <command> <args...>` lines, `#` comments, as tests/harness/ui_script.cpp parses them."""
    steps = []
    for line in path.read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        tok = line.split()
        steps.append((int(tok[0]), tok[1], tok[2:]))
    return steps


# Script commands that are not panel input on a real Deluge, which the runner passes over.
NOT_INPUT = {"board", "released", "model", "notice"}


def check_steps(script: Path, steps: list[tuple[int, str, list[str]]]) -> None:
    """Refuses a command the runner does not know, which would otherwise do nothing and leave the snapshots after it
    differing with no hint why, and a snapshot name used twice, whose second window would hide the first."""
    known = {
        "button",
        "pad",
        "midi",
        *MIDI_STATUS,
        "random_colour",
        "encoder",
        "load",
        "snapshot",
        "quit",
        *NOT_INPUT,
    }
    named = set()
    for _, cmd, args in steps:
        if cmd not in known:
            raise ValueError(f"{script.name}: unknown command {cmd!r}")
        if cmd == "snapshot":
            if args[0] in named:
                raise ValueError(f"{script.name}: snapshot {args[0]!r} twice")
            named.add(args[0])


def unique_scripts(named: list[Path]) -> list[Path]:
    """Every script @named names, a directory standing for its `*.txt`, each once and in the order first named. A
    repeat is reported as it is dropped; two different scripts with one name raise ValueError, since their legs would
    share one name and one got/ directory."""
    expanded: list[Path] = []
    for s in named:
        expanded += sorted(s.glob("*.txt")) if s.is_dir() else [s]
    seen: dict[Path, Path] = {}
    by_stem: dict[str, Path] = {}
    out: list[Path] = []
    for s in expanded:
        key = s.resolve()
        if key in seen:
            print(f"UI-FLOWS-NOTE {s}: named twice, runs once", flush=True)
            continue
        if s.stem in by_stem:
            raise ValueError(f"{by_stem[s.stem]} and {s} share the leg name {s.stem!r}")
        seen[key] = s
        by_stem[s.stem] = s
        out.append(s)
    return out
