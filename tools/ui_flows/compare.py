"""Compare two runs of the same flows: each snapshot is the same on both or differs.

A snapshot is compared part by part: each display's OLED, the lit pads, each LED, the gold knobs' rings, the DIN MIDI
out and each kind of backend-only line (pad flashes, PIC settings). A part's value is the set of values the window
showed, so two windows that showed the same panels in another order are the same.

Each run's results.json names its backend. Two backends are compared across (`cross_backend`): each part of the side
that showed less must be within the other's, since the host app shows one panel where the emulator and the device show
a whole window, and their windows start at different moments; the host app's `blink` LED is the same as a window that
showed it lit. Backend-only lines are compared only when neither run is the host app's, which writes none.
"""

from __future__ import annotations

import json
from pathlib import Path

from ui_flows import snapshot as s

BLINK = "blink"


def parts(
    snap: s.Snapshot, *, cross_backend: bool = False, extras: bool = True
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
            if cross_backend and value.startswith(BLINK):
                value = BLINK
            out.setdefault(f"LED {led}", set()).add(value)
        if extras:
            for line in p.extras:
                out.setdefault(f"extra {line.split()[0]}", set()).add(line)
    out["midi"] = {snap.midi.hex(" ")}
    return {k: frozenset(v) for k, v in out.items()}


def _within(less: frozenset[str], more: frozenset[str]) -> bool:
    """Whether a part @less showed is within the part @more showed, across backends. A blink (the host app's) matches
    a window that showed the LED lit, dark moments or not, and never one that kept it dark."""
    if BLINK in less or BLINK in more:
        window = less if BLINK in more else more
        return "on" in window and window <= {"on", "off", BLINK}
    return less <= more


def _what(name: str, a: frozenset[str], b: frozenset[str]) -> str:
    if name.startswith("oled") or name in ("pads", "indicators"):
        return f"{name}: {len(a)} value(s) against {len(b)}, {len(a ^ b)} not on both"
    return (
        f"{name}: {', '.join(sorted(a)) or '-'} against {', '.join(sorted(b)) or '-'}"
    )


def differences(
    a: s.Snapshot, b: s.Snapshot, *, cross_backend: bool = False, extras: bool = True
) -> list[str]:
    """What differs between two snapshots of the same step, one line per part; empty when they are the same."""
    pa, pb = (
        parts(a, cross_backend=cross_backend, extras=extras),
        parts(b, cross_backend=cross_backend, extras=extras),
    )
    out = []
    for name in sorted(pa.keys() | pb.keys()):
        va = pa.get(name, frozenset({"off"} if name.startswith("LED ") else ()))
        vb = pb.get(name, frozenset({"off"} if name.startswith("LED ") else ()))
        # A part only one side showed differs: an empty set would be within anything.
        same = va == vb or (
            cross_backend and va and vb and (_within(va, vb) or _within(vb, va))
        )
        if not same:
            out.append(_what(name, va, vb))
    return out


def _legs(run: Path) -> set[str]:
    """A run's leg directories; a backend keeps its own files in a dot directory beside them."""
    if not run.is_dir():
        return set()
    return {p.name for p in run.iterdir() if p.is_dir() and not p.name.startswith(".")}


def results(run: Path) -> dict:
    """A run's results.json (`backend`, and `legs`: each leg's `status`), or an empty one for a run that has none."""
    path = run / "results.json"
    return json.loads(path.read_text()) if path.exists() else {}


def compare_runs(a: Path, b: Path, out: Path) -> tuple[int, int]:
    """Compares every leg directory of run `a` with run `b`'s, writes diff.txt (one line per differing snapshot and per
    failed leg) and report.json into `out`, prints the summary line last and returns how many snapshots differ and how
    many legs failed on either side. A run with no results.json counts as the other's backend."""
    out.mkdir(parents=True, exist_ok=True)
    ra, rb = results(a), results(b)
    backends = {r["backend"] for r in (ra, rb) if "backend" in r}
    cross = len(backends) > 1
    extras = "host" not in backends or not cross
    failed = {
        leg: f"failed on {side}: {r['status']}"
        for side, run in (("a", ra), ("b", rb))
        for leg, r in run.get("legs", {}).items()
        if r.get("status") != "ok"
    }
    report: dict[str, list[str]] = {}
    legs = sorted(_legs(a) | _legs(b) | failed.keys())
    total = 0
    for leg in legs:
        if leg in failed:
            report[leg] = [failed[leg]]
            continue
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
                cross_backend=cross,
                extras=extras,
            )
            if diff:
                report[f"{leg}/{name}"] = diff
    (out / "report.json").write_text(json.dumps(report, indent=1) + "\n")
    (out / "diff.txt").write_text(
        "".join(f"{k}: {'; '.join(v)}\n" for k, v in report.items())
    )
    differ = len(report) - len(failed)
    print(
        f"UI-FLOWS legs={len(legs)} snapshots={total} differ={differ} failed={len(failed)}"
    )
    return differ, len(failed)
