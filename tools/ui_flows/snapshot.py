"""One snapshot model for every backend, and its on-disk text form.

The form is the host app's (golden_vt_render's `ui_script` scenario) extended to a window: a snapshot's first panel is
`<name>.oled<i>.pbm` (P1, one per display) and `<name>.state` (`led <Name> on|blink <ms>`, `pad x y r g b`,
`indicator lower|upper a b c d`, then any backend-only lines); a further panel k the same as `<name>@w<k>.*`; the DIN
MIDI sent since the previous snapshot is `<name>.midi`, its bytes in hex separated by white space (`90 3c 64`). The host app shows one panel per snapshot; the
emulator and the device show every distinct panel of the snapshot's window.
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path

from ui_flows import REPO
from ui_flows.flow import button_table

STATE_PAD = re.compile(r"^pad (\d+) (\d+) (\d+) (\d+) (\d+)$")
STATE_LED = re.compile(r"^led (\S+) (on|blink \d+)$")
STATE_IND = re.compile(r"^indicator (lower|upper) (\d+) (\d+) (\d+) (\d+)$")
LED_DEF = re.compile(r"^\s*([A-Z0-9_]+)\s*=\s*fromCartesian\((\w+)\)")
COORD_DEF = re.compile(r"(\w+ButtonCoord)\s*=?\s*\{\s*(\d+)\s*,\s*(\d+)\s*\}")
INDICATORS = ("lower", "upper")


@dataclass(frozen=True)
class Panel:
    oleds: tuple  # per display: rows of 0/1
    pads: tuple  # lit pads (x, y, r, g, b), sorted
    leds: tuple  # (button name, "on" | "blink <ms>"), sorted; an LED that is off is absent
    indicators: tuple  # the gold knobs' rings: (lower levels, upper levels)
    extras: tuple = ()  # backend-only lines ("flash x y c", "pic <setting> <value>"), sorted


@dataclass(frozen=True)
class Snapshot:
    panels: tuple  # the distinct panels the window showed, first seen first
    midi: bytes = b""  # DIN MIDI sent since the previous snapshot


def led_names(repo: Path = REPO) -> dict[str, str]:
    """IndicatorLED name -> the shell's button name, through the button coordinate both are defined by."""
    coords = {
        m[1]: (int(m[2]), int(m[3]))
        for m in COORD_DEF.finditer((repo / "src/definitions_cxx.hpp").read_text())
    }
    by_xy = {xy: name for name, xy in button_table().items()}
    out = {}
    for line in (repo / "src/deluge/hid/led/indicator_leds.h").read_text().splitlines():
        m = LED_DEF.match(line)
        if m and m[2] in coords and coords[m[2]] in by_xy:
            out[m[1]] = by_xy[coords[m[2]]]
    return out


def _stem(name: str, k: int) -> str:
    return name if k == 0 else f"{name}@w{k}"


def _read_pbm(p: Path) -> tuple:
    tokens = p.read_text().split()
    if tokens[0] != "P1":
        raise ValueError(f"{p}: not a P1 bitmap")
    w, h = int(tokens[1]), int(tokens[2])
    bits = [int(c) for t in tokens[3:] for c in t]
    return tuple(tuple(bits[y * w : (y + 1) * w]) for y in range(h))


def _write_pbm(p: Path, rows: tuple) -> None:
    body = "\n".join(" ".join(map(str, r)) for r in rows)
    p.write_text(f"P1\n{len(rows[0])} {len(rows)}\n{body}\n")


def _read_panel(d: Path, stem: str) -> Panel:
    oleds = []
    while (d / f"{stem}.oled{len(oleds)}.pbm").exists():
        oleds.append(_read_pbm(d / f"{stem}.oled{len(oleds)}.pbm"))
    pads, leds, ind, extras = [], [], {}, []
    for line in (d / f"{stem}.state").read_text().splitlines():
        if m := STATE_PAD.match(line):
            pads.append(tuple(int(v) for v in m.groups()))
        elif m := STATE_LED.match(line):
            leds.append((m[1], m[2]))
        elif m := STATE_IND.match(line):
            ind[m[1]] = tuple(int(v) for v in m.groups()[1:])
        elif line.strip():
            extras.append(line)
    indicators = tuple(ind[k] for k in INDICATORS if k in ind)
    return Panel(
        tuple(oleds),
        tuple(sorted(pads)),
        tuple(sorted(leds)),
        indicators,
        tuple(sorted(extras)),
    )


def read(directory: Path, name: str) -> Snapshot:
    """The snapshot `name` in a leg's directory, written by `write` or by the host app."""
    panels = []
    while (directory / f"{_stem(name, len(panels))}.state").exists():
        panels.append(_read_panel(directory, _stem(name, len(panels))))
    if not panels:
        raise FileNotFoundError(directory / f"{name}.state")
    midi = directory / f"{name}.midi"
    return Snapshot(tuple(panels), read_midi(midi) if midi.exists() else b"")


def write(directory: Path, name: str, snap: Snapshot) -> None:
    directory.mkdir(parents=True, exist_ok=True)
    for k, p in enumerate(snap.panels):
        stem = _stem(name, k)
        for i, rows in enumerate(p.oleds):
            _write_pbm(directory / f"{stem}.oled{i}.pbm", rows)
        lines = [f"led {n} {v}" for n, v in p.leds]
        lines += [f"pad {x} {y} {r} {g} {b}" for x, y, r, g, b in p.pads]
        lines += [
            f"indicator {w} {' '.join(map(str, lv))}"
            for w, lv in zip(INDICATORS, p.indicators)
        ]
        (directory / f"{stem}.state").write_text(
            "".join(f"{line}\n" for line in [*lines, *p.extras])
        )
    if snap.midi:
        (directory / f"{name}.midi").write_text(snap.midi.hex(" ") + "\n")


def read_midi(path: Path) -> bytes:
    """A `.midi` file's bytes: hex pairs separated by white space, as the host app writes them (an empty file, or one
    holding only a newline, is no MIDI)."""
    return bytes.fromhex("".join(path.read_text().split()))


def names(directory: Path) -> list[str]:
    """The snapshots in a leg's directory."""
    return sorted(
        p.name.removesuffix(".state")
        for p in directory.glob("*.state")
        if "@w" not in p.name
    )


def from_emu(panels: list[dict], leds: dict[str, str]) -> Snapshot:
    """An emulator or device window, as the emulator backend samples it (dicts of `oled`, `pads`, `leds`, `gold`,
    `flashes`, `pic` and `midi`), as a Snapshot; `leds` names each IndicatorLED's button (`led_names`). Repeated
    panels collapse."""
    seen: list[Panel] = []
    for e in panels:
        lit = tuple(
            sorted(
                (x, y, *c)
                for x, col in enumerate(e["pads"])
                for y, c in enumerate(col)
                if any(c)
            )
        )
        on = tuple(sorted((leds.get(n, n), "on") for n, v in e["leds"].items() if v))
        extras = [f"flash {' '.join(map(str, f))}" for f in e.get("flashes", ())]
        extras += [f"pic {k} {v}" for k, v in sorted(e.get("pic", {}).items())]
        p = Panel(
            (tuple(tuple(int(v) for v in r) for r in e["oled"]),),
            lit,
            on,
            tuple(tuple(g) for g in e["gold"]),
            tuple(sorted(extras)),
        )
        if p not in seen:
            seen.append(p)
    midi = panels[-1].get("midi", "") if panels else ""
    return Snapshot(tuple(seen), bytes.fromhex(midi.replace(" ", "")))
