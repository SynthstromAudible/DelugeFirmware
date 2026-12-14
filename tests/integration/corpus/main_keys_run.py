#!/usr/bin/env python3
"""Main's keys next keeps: songs and presets saved by upstream main lose none of them through next.

Each fixture under tests/fixtures/main_keys/ is a file as upstream main 2516a216c saves it, holding the keys
src/project/main_keys.h lists. The song_roundtrip / preset_roundtrip drivers load it, save it, reload the save and save
again (the two saves must match: the driver's fixed point), and this runner checks the first save holds each expected
key at its element with main's text, as many times as the fixture holds it and no more (a port that starts writing a
key while its row is still listed would write it twice).

Gate main-keys:
    the keys are the rows of src/project/main_keys.h; a song comes back as next's legacy-form JSON (a sound's
    defaultParams only in a preset, as next writes no instrument defaultParams in a song), a preset as XML over main's
    file with each kept scalar an attribute of its element

Usage:
    ./dbt test main-keys
    python3 tests/integration/corpus/main_keys_run.py [--binary PATH] [--dump DIR]
"""

import argparse
import json
import os
import sys
import tempfile
import xml.etree.ElementTree as ET
from collections import Counter

import driver

FIXTURES = os.path.join(str(driver.REPO), "tests", "fixtures", "main_keys")
ELEMENT = "<element>"

# (element, key, main's text, count). For the keys in KEYS_CHECKED_WHOLE, an element also holds the key no more often
# than listed; the others (keys next also writes, ValueOf) are checked per value only.
SONG = [
    ("section", "colour", "5", 1),
    ("noteRow", "lockParams", "volume,pan", 1),
    ("noteRow", "noteLocks", "0x00000000000000010000000000000002", 1),
    ("osc1", "loopCrossfadeMs", "200", 1),
    ("osc1", "loopMode", "4", 1),
    ("sampleRange", "velocityRangeMin", "2", 1),
    ("sampleRange", "velocityRangeMax", "64", 1),
    ("sampleRange", "variantVolume", "40", 1),
    ("sampleRange", "variantVolume", "30", 1),
    ("sampleRange", "rrMode", "2", 1),
    ("sampleRange", "roundRobinAlternates", ELEMENT, 1),
    ("alternate", "fileName", "SAMPLES/MK/low2.wav", 1),
    ("modulator1", "warp", "3", 1),
    ("modulator1", "ratio", "0x40000000", 1),
    ("sound", "mode", "va", 1),
    ("sound", "lpfMode", "LPG", 1),
    ("sound", "modFXType", "trio", 1),
    ("song", "modFXType", "trio", 1),
    ("sound", "distortionMode", "1", 1),
    ("kit", "distortionMode", "1", 1),
    ("audioTrack", "distortionMode", "1", 1),
    ("song", "distortionMode", "1", 1),
    ("sound", "chokeGroup", "3", 1),
    ("songParams", "saturation", "0x30000000", 1),
    # A song's instruments are saved without defaultParams (next writes their baselines instead): a sound's kept
    # default params come back in a preset only (the preset cases).
    ("defaultParams", "saturation", "0x20000000", 0),
    ("soundParams", "saturation", "0x10000000", 1),
]
KEYS_CHECKED_WHOLE = {
    "colour",
    "lockParams",
    "noteLocks",
    "loopCrossfadeMs",
    "velocityRangeMin",
    "velocityRangeMax",
    "variantVolume",
    "rrMode",
    "roundRobinAlternates",
    "warp",
    "distortionMode",
    "chokeGroup",
    "saturation",
}

SYNTH = [
    ("sound", "mode", "va", 1),
    ("sound", "lpfMode", "LPG", 1),
    ("sound", "modFXType", "trio", 1),
    ("sound", "distortionMode", "1", 1),
    ("osc1", "loopMode", "4", 1),
    ("osc1", "loopCrossfadeMs", "200", 1),
    ("sampleRange", "velocityRangeMin", "2", 1),
    ("sampleRange", "velocityRangeMax", "64", 1),
    ("sampleRange", "variantVolume", "40", 1),
    ("sampleRange", "variantVolume", "30", 1),
    ("sampleRange", "rrMode", "2", 1),
    ("sampleRange", "roundRobinAlternates", ELEMENT, 1),
    ("alternate", "velocityRangeMin", "65", 1),
    ("defaultParams", "saturation", "0x20000000", 1),
]
KIT = [
    ("kit", "modFXType", "trio", 1),
    ("kit", "distortionMode", "1", 1),
    ("sound", "chokeGroup", "3", 1),
    ("defaultParams", "saturation", "0x30000000", 1),
]
# Main writes these as child elements; every other kept key of a preset comes back as an attribute of its element.
ELEMENT_KEYS = {"rrMode", "roundRobinAlternates"}

CASES = [
    ("SONG_MAIN_KEYS.XML", "song", None, SONG),
    ("SYNTH_MAIN_KEYS.XML", "preset", "SYNTH", SYNTH),
    ("KIT_MAIN_KEYS.XML", "preset", "KIT", KIT),
]


def walk_json(name, node, out):
    """(element, key, text) for every member of a legacy-form JSON element tree."""
    if isinstance(node, dict):
        for key, value in node.items():
            if isinstance(value, dict):
                out.append((name, key, ELEMENT))
                walk_json(key, value, out)
            elif isinstance(value, list):
                out.append((name, key, ELEMENT))
                for item in value:
                    if isinstance(item, dict) and len(item) == 1:
                        ((inner, child),) = item.items()
                        walk_json(inner, child, out)
                    else:
                        walk_json(key, item, out)
            else:
                out.append((name, key, str(value)))


def walk_xml(element, out, attributes=None):
    """(element, key, text) for every attribute and child of an XML element tree; a text-only child is a scalar. Each
    attribute's (element, key) also goes in `attributes` when given."""
    for key, value in element.attrib.items():
        out.append((element.tag, key, value))
        if attributes is not None:
            attributes.add((element.tag, key))
    for child in element:
        if not child.attrib and len(child) == 0:
            out.append((element.tag, child.tag, (child.text or "").strip()))
        else:
            out.append((element.tag, child.tag, ELEMENT))
            walk_xml(child, out, attributes)


def members_of(saved: bytes, attributes=None):
    out = []
    text = saved.decode("utf-8", errors="replace").lstrip()
    if text.startswith("{"):
        root = json.loads(text)
        for name, node in root.items():
            walk_json(name, node, out)
    else:
        walk_xml(
            ET.fromstring(
                text.split("?>", 1)[-1] if text.startswith("<?xml") else text
            ),
            out,
            attributes,
        )
    return out


def check(case, saved: bytes) -> list[str]:
    fixture, kind, _, expected = case
    attributes = set()
    members = members_of(saved, attributes)
    seen = Counter(members)
    problems = []
    for element, key, text, count in expected:
        got = seen[(element, key, text)]
        if got != count:
            problems.append(
                f"{fixture}: {element}@{key}={text!r} written {got} time(s), expected {count}"
            )
    totals = Counter()
    for element, key, _, count in expected:
        if key in KEYS_CHECKED_WHOLE:
            totals[(element, key)] += count
    for (element, key), total in totals.items():
        written = sum(1 for (e, k, _) in members if (e, k) == (element, key))
        if written != total:
            problems.append(
                f"{fixture}: {element}@{key} written {written} time(s), expected {total}"
            )
    if kind == "preset":
        for element, key, text, count in expected:
            if count and key not in ELEMENT_KEYS and (element, key) not in attributes:
                problems.append(
                    f"{fixture}: {element}@{key} is not written as an attribute"
                )
    return problems


def run_case(binary, case, timeout, dump, wrapper=""):
    fixture, kind, preset_kind, _ = case
    path = os.path.join(FIXTURES, fixture)
    with tempfile.NamedTemporaryFile(suffix=".gen1", delete=False) as tf:
        out_path = tf.name
    try:
        if kind == "song":
            r = driver.run(binary, "song_roundtrip", [path, out_path], timeout, wrapper)
        else:
            r = driver.run(
                binary,
                "preset_roundtrip",
                [path, preset_kind, out_path],
                timeout,
                wrapper,
            )
        saved = b""
        if os.path.exists(out_path):
            with open(out_path, "rb") as fh:
                saved = fh.read()
        if dump and saved:
            os.makedirs(dump, exist_ok=True)
            with open(os.path.join(dump, fixture + ".gen1"), "wb") as fh:
                fh.write(saved)
        if r.returncode != 0:
            tail = (r.stderr.strip().splitlines() or [""])[-1]
            return [f"{fixture}: the driver exited {r.returncode} ({tail})"]
        return check(case, saved)
    finally:
        os.unlink(out_path)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--binary", default=str(driver.default_binary()))
    parser.add_argument("--timeout", type=float, default=60)
    parser.add_argument("--dump", help="keep each first save in this directory")
    parser.add_argument(
        "--wrapper", default="", help="run the driver under this (an emulator, say)"
    )
    parser.add_argument(
        "--corpus", help="unused: the fixtures are committed, no corpus is read"
    )
    args = parser.parse_args()
    problems = []
    for case in CASES:
        found = run_case(args.binary, case, args.timeout, args.dump, args.wrapper)
        print(("FAIL " if found else "ok   ") + case[0])
        problems += found
    for problem in problems:
        print("  " + problem)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
