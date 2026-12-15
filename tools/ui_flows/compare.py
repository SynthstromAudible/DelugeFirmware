"""Compare two runs of the same flows: each snapshot is the same on both or differs.

A snapshot is compared part by part: each display's OLED, the lit pads, each LED, the gold knobs' rings, the DIN MIDI
out and each kind of backend-only line. A part's value is the set of values the window showed, so two windows that
showed the same panels in another order are the same. Comparing two backends (`cross_backend`), backend-only lines
are left out, a blinking LED counts as both on and off, and each part of the side that showed less must be within the
other's: the host app's one panel against an emulator's whole window.
"""

from __future__ import annotations

import json
from pathlib import Path

from ui_flows import snapshot as s


def parts(
    snap: s.Snapshot, *, cross_backend: bool = False
) -> dict[str, frozenset[str]]:
    out: dict[str, set[str]] = {}
    named = {n for p in snap.panels for n, _ in p.leds}
    for p in snap.panels:
        for i, rows in enumerate(p.oleds):
            out.setdefault(f"oled{i}", set()).add(json.dumps(rows))
        out.setdefault("pads", set()).add(json.dumps(p.pads))
        out.setdefault("indicators", set()).add(json.dumps(p.indicators))
        shown = dict(p.leds)
        for led in named:
            value = shown.get(led, "off")
            values = (
                {"on", "off"}
                if cross_backend and value.startswith("blink")
                else {value}
            )
            out.setdefault(f"LED {led}", set()).update(values)
        if not cross_backend:
            for line in p.extras:
                out.setdefault(f"extra {line.split()[0]}", set()).add(line)
    out["midi"] = {snap.midi.hex(" ")}
    return {k: frozenset(v) for k, v in out.items()}


def _what(name: str, a: frozenset[str], b: frozenset[str]) -> str:
    if name.startswith("oled") or name in ("pads", "indicators"):
        return f"{name}: {len(a)} value(s) against {len(b)}, {len(a ^ b)} not on both"
    return (
        f"{name}: {', '.join(sorted(a)) or '-'} against {', '.join(sorted(b)) or '-'}"
    )


def differences(
    a: s.Snapshot, b: s.Snapshot, *, cross_backend: bool = False
) -> list[str]:
    """What differs between two snapshots of the same step, one line per part; empty when they are the same."""
    pa, pb = (
        parts(a, cross_backend=cross_backend),
        parts(b, cross_backend=cross_backend),
    )
    out = []
    for name in sorted(pa.keys() | pb.keys()):
        va = pa.get(name, frozenset({"off"} if name.startswith("LED ") else ()))
        vb = pb.get(name, frozenset({"off"} if name.startswith("LED ") else ()))
        same = va == vb or (cross_backend and (va <= vb or vb <= va))
        if not same:
            out.append(_what(name, va, vb))
    return out


def _legs(run: Path) -> set[str]:
    """A run's leg directories; a backend keeps its own files in a dot directory beside them."""
    if not run.is_dir():
        return set()
    return {p.name for p in run.iterdir() if p.is_dir() and not p.name.startswith(".")}


def compare_runs(a: Path, b: Path, out: Path, *, cross_backend: bool = False) -> int:
    """Compares every leg directory of run `a` with run `b`'s, writes diff.txt (one line per differing snapshot) and
    report.json into `out`, prints the summary line last and returns how many snapshots differ."""
    out.mkdir(parents=True, exist_ok=True)
    report: dict[str, list[str]] = {}
    legs = sorted(_legs(a) | _legs(b))
    total = 0
    for leg in legs:
        na = s.names(a / leg) if (a / leg).is_dir() else []
        nb = s.names(b / leg) if (b / leg).is_dir() else []
        for name in sorted(set(na) | set(nb)):
            total += 1
            if name not in na or name not in nb:
                report[f"{leg}/{name}"] = [
                    "missing on " + ("a" if name not in na else "b")
                ]
                continue
            diff = differences(
                s.read(a / leg, name),
                s.read(b / leg, name),
                cross_backend=cross_backend,
            )
            if diff:
                report[f"{leg}/{name}"] = diff
    (out / "report.json").write_text(json.dumps(report, indent=1) + "\n")
    (out / "diff.txt").write_text(
        "".join(f"{k}: {'; '.join(v)}\n" for k, v in report.items())
    )
    print(f"UI-FLOWS legs={len(legs)} snapshots={total} differ={len(report)}")
    return len(report)
