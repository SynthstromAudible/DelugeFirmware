#!/usr/bin/env python3
"""A kit song upgraded to name its rows' drums by id loads, saves and renders as it did when they named them by position.

The upgrader's drum-ids pass rewrites each kit clip row's `drumIndex` (the drum's position in its kit) as `drumId` (the
drum's id), giving every drum an id. The proof is against the firmware the pass was written for: a reference
golden_vt_render built before the change, run on the corpus as the upgrader before the pass made it, against this
tree's golden_vt_render on the corpus as this tree's upgrader makes it.

For each song in the test corpus with a kit row, matched by its path in the reference corpus:
  save   the two saves (save(load(song)) through the song_roundtrip driver) must be equal once normalized: each kit row's
         drumId or drumIndex becomes the position of its drum in its kit's soundSources, the drums' ids are dropped,
         and so is the saving firmware's version.
  render the song rendered through render_song from a card holding only the song (so samples are absent and sample
         drums are silent; the corpus fixtures' sample-backed renders are gated by render-song-corpus and stem-export)
         must give the same PCM.

    KIT_ROWS_REFERENCE_BINARY=<golden_vt_render> KIT_ROWS_REFERENCE_CORPUS=<SONGS> \\
        python3 tests/integration/corpus/kit_rows_differential.py [--filter S] [--no-render]

DELUGE_SONG_CORPUS is the test corpus. A song only the test corpus holds fails. Prints KIT-ROWS OK=<n> FAIL=<n> and
KIT-ROWS-FAIL <song>: <why> per failure; exits 1 on any failure or when no kit song is found.

Gate kit-rows-differential:
    kit songs upgraded to drumId save (drum positions compared) and render exactly as they did with drumIndex on the
    firmware before the change: KIT_ROWS_REFERENCE_BINARY and KIT_ROWS_REFERENCE_CORPUS name that firmware's
    golden_vt_render and the corpus as its upgrader made it
"""

import argparse
import difflib
import hashlib
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import driver
import songs_run

ROW_LINKS = ("drumId", "drumIndex")


def kit_song(path: Path) -> bool:
    """Whether the song holds a kit row that names its drum."""
    text = path.read_text(encoding="utf-8", errors="replace")
    return any(f'"{link}"' in text or f"{link}=" in text for link in ROW_LINKS)


def _kits(song: dict) -> list:
    """Each kit the song holds, as (presetName, presetSlot, presetSubSlot, soundSources)."""
    kits = []
    for instrument in song.get("instruments", []):
        kit = instrument.get("kit")
        if kit is not None:
            kits.append(
                (
                    kit.get("presetName"),
                    kit.get("presetSlot"),
                    kit.get("presetSubSlot"),
                    kit.get("soundSources", []),
                )
            )
    return kits


def _kit_of(kits: list, clip: dict) -> list:
    """The soundSources of the kit @p clip plays, found as the firmware and the upgrader find it: by name, or by slot and
    sub-slot. Raises ValueError unless exactly one kit is found."""
    name = clip.get("instrumentPresetName")
    slot, sub_slot = (
        clip.get("instrumentPresetSlot"),
        clip.get("instrumentPresetSubSlot"),
    )
    found = [
        sources
        for kit_name, kit_slot, kit_sub_slot, sources in kits
        if (name is not None and kit_name == name)
        or (slot is not None and kit_slot == slot and kit_sub_slot == sub_slot)
    ]
    if len(found) != 1:
        raise ValueError(f"clip {name or (slot, sub_slot)} names {len(found)} kits")
    return found[0]


def _drum(element: dict) -> dict:
    """The drum a soundSources element holds (its one value: a sound, midiOutput or gateOutput)."""
    return next(iter(element.values()))


def normalize(document: dict) -> dict:
    """@p document with each kit row's drum named by its position in its kit, and the drums' ids and the saving
    firmware's version dropped. Raises
    ValueError for a row whose kit cannot be found, a kit holding one id twice, or an id its kit lacks."""
    song = document["song"]
    kits = _kits(song)

    def visit(node):
        if isinstance(node, list):
            for item in node:
                visit(item)
            return
        if not isinstance(node, dict):
            return
        clip = node.get("instrumentClip")
        if isinstance(clip, dict):
            rows = [row.get("noteRow", row) for row in clip.get("noteRows", [])]
            if any(link in row for row in rows for link in ROW_LINKS):
                sources = _kit_of(kits, clip)
                ids = [_drum(e).get("id") for e in sources]
                if len(set(ids)) != len(ids):
                    raise ValueError(f"a kit holds a drum id twice: {ids}")
                for row in rows:
                    if "drumId" in row:
                        if row["drumId"] not in ids:
                            raise ValueError(
                                f"a row names drum id {row['drumId']}, which its kit lacks"
                            )
                        row["drumPosition"] = ids.index(row.pop("drumId"))
                    elif "drumIndex" in row:
                        row["drumPosition"] = row.pop("drumIndex")
        for value in node.values():
            visit(value)

    visit(song)
    # The version is the saving firmware's, which differs between the two builds by design
    document.pop("firmwareVersion", None)
    song.pop("firmwareVersion", None)
    for *_, sources in kits:
        for element in sources:
            _drum(element).pop("id", None)
    return document


def saved(binary: str, song: Path, timeout: float, scratch: Path, tag: str):
    """(document, why) of save(load(song)) by @p binary: the saved JSON, or None and why not."""
    stem = scratch / tag
    rc, digest, tail = songs_run.run_driver(
        [], binary, str(song), timeout, dump_stem=str(stem)
    )
    path = stem.with_suffix(".json")
    if digest is None or not path.exists():
        return None, f"{tag} round trip rc={rc} {tail}"
    return json.loads(path.read_text()), ""


def rendered(binary: str, song: Path, timeout: float, scratch: Path, tag: str):
    """(sha256, why) of the PCM render_song captures playing @p song from a card holding only it."""
    tree = scratch / f"{tag}-card"
    (tree / "SONGS").mkdir(parents=True)
    (tree / "SONGS" / song.name).write_bytes(song.read_bytes())
    pcm = scratch / f"{tag}.pcm"
    env = dict(os.environ)
    env.update(
        {
            "GOLDEN_SCENARIO": "render_song",
            "RENDER_TREE": str(tree),
            "RENDER_SONG": f"SONGS/{song.name}",
            "RENDER_PCM_OUT": str(pcm),
        }
    )
    try:
        proc = subprocess.run(
            [binary],
            env=env,
            capture_output=True,
            text=True,
            errors="replace",
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired:
        return None, f"{tag} render timed out"
    if not pcm.exists() or pcm.stat().st_size == 0:
        tail = (proc.stdout.strip().splitlines() or [""])[-1]
        return None, f"{tag} render exit {proc.returncode} captured nothing: {tail}"
    return hashlib.sha256(pcm.read_bytes()).hexdigest(), ""


def first_difference(reference: dict, test: dict) -> str:
    a = json.dumps(reference, indent=1, sort_keys=True).splitlines()
    b = json.dumps(test, indent=1, sort_keys=True).splitlines()
    for line in difflib.unified_diff(a, b, "reference", "test", n=0, lineterm=""):
        if line.startswith(("-", "+")) and not line.startswith(("---", "+++")):
            return line.strip()
    return "(equal)"


def check(name: str, reference: Path, test: Path, args) -> str:
    """Why the song fails, or "" when it passes."""
    if not reference.exists():
        return f"the reference corpus lacks {name}"
    with tempfile.TemporaryDirectory(prefix="kit-rows.") as tmp:
        scratch = Path(tmp)
        ref_doc, why = saved(
            args.reference_binary, reference, args.timeout, scratch, "reference"
        )
        if ref_doc is None:
            return why
        test_doc, why = saved(args.binary, test, args.timeout, scratch, "test")
        if test_doc is None:
            return why
        try:
            ref_norm, test_norm = normalize(ref_doc), normalize(test_doc)
        except (ValueError, KeyError, StopIteration) as e:
            return f"cannot normalize: {e}"
        if ref_norm != test_norm:
            return f"saves differ: {first_difference(ref_norm, test_norm)}"
        if args.no_render:
            return ""
        ref_pcm, why = rendered(
            args.reference_binary, reference, args.timeout, scratch, "reference"
        )
        if ref_pcm is None:
            return why
        test_pcm, why = rendered(args.binary, test, args.timeout, scratch, "test")
        if test_pcm is None:
            return why
        if ref_pcm != test_pcm:
            return f"renders differ: {ref_pcm[:16]} -> {test_pcm[:16]}"
    return ""


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", default=str(driver.default_binary()))
    ap.add_argument(
        "--reference-binary", default=os.environ.get("KIT_ROWS_REFERENCE_BINARY")
    )
    ap.add_argument(
        "--reference-corpus", default=os.environ.get("KIT_ROWS_REFERENCE_CORPUS")
    )
    ap.add_argument("--corpus", default=driver.default_corpus())
    ap.add_argument("--filter", default="")
    ap.add_argument("--no-render", action="store_true")
    ap.add_argument("--timeout", type=float, default=600)
    ap.add_argument("--jobs", type=int, default=driver.default_jobs())
    args = ap.parse_args(argv)
    driver.announce_corpus(args.corpus)
    for what, value in (
        ("KIT_ROWS_REFERENCE_BINARY", args.reference_binary),
        ("KIT_ROWS_REFERENCE_CORPUS", args.reference_corpus),
        ("DELUGE_SONG_CORPUS", args.corpus),
    ):
        if not value:
            print(f"KIT-ROWS-FAIL: {what} is not set")
            return 1
    corpus, reference = Path(args.corpus), Path(args.reference_corpus)
    songs = [
        path
        for path in sorted(corpus.rglob("*"))
        if path.suffix.lower() in (".json", ".xml")
        and args.filter in str(path)
        and kit_song(path)
    ]
    names = [str(path.relative_to(corpus)) for path in songs]
    results = driver.map_ordered(
        lambda pair: check(pair[0], reference / pair[0], pair[1], args),
        list(zip(names, songs)),
        args.jobs,
    )
    failed = 0
    for name, why in zip(names, results):
        if why:
            failed += 1
            print(f"KIT-ROWS-FAIL {name}: {why}")
        else:
            print(f"KIT-ROWS-OK {name}")
    print(f"KIT-ROWS OK={len(names) - failed} FAIL={failed}")
    if not names:
        print("KIT-ROWS-FAIL: no kit song found")
        return 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
