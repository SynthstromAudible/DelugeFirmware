#!/usr/bin/env python3
"""Model decode differential runner. Runs the model_decode_diff driver over the committed synthetic songs (each must
load) and, when there is one, the BYO song corpus: load, save, then require the model's decode of the saved song to
equal the records the engine loader leaves in the model. The driver is self-checking (exit 0 = equal, 1 = load error,
3 = a record differs). Each committed legacy song holds a form only tools/deluge-upgrade reads, and must be refused (exit
1).

The driver is the model_decode_diff scenario of golden_vt_render (driver.py); `./dbt test model-decode-diff` runs this.

Gate model-decode-diff:
    decode reads a saved song's model records exactly as the engine loader does: every synthetic song (and every corpus
    song when there is a corpus) is loaded, saved, and the saved bytes both loaded by the engine and decoded by the
    model alone; the song-level records, the arrangement, the MIDI mapping table and every clip, audio clip, output and
    drum record must be equal, and each owner's baselines and every held lane of every set, in the file as read and as
    saved; and every preset in the SYNTHS and KITS folders beside the corpus, loaded into a fresh
    song as the app loads one, must hold the records, slots and bindings the model decodes from it; and every committed
    legacy song is refused with a load error, never loaded or frozen on
"""

import argparse
import os
import sys

import driver

SYNTHETIC = os.path.join(driver.GOLDEN, "songs", "synthetic")
LEGACY = os.path.join(driver.GOLDEN, "songs", "legacy")
# Main-saved songs holding every key main writes that next keeps (project/main_keys.h): the loader keeps them on the
# model's records, and the model's decode of the saved song must keep the same.
MAIN_KEYS = os.path.join(driver.REPO, "tests/fixtures/main_keys")
UPSTREAM_5425 = os.path.join(driver.REPO, "tests/fixtures/upstream_5425")

# What a case's driver exit must be: a synthetic song loads, a legacy song is refused, a corpus file may do either.
LOAD, REFUSE, EITHER = "load", "refuse", "either"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--binary", default=str(driver.default_binary()))
    ap.add_argument("--wrapper", default="")
    ap.add_argument("--corpus", default=driver.default_corpus() or "")
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--jobs", type=int, default=driver.default_jobs())
    args = ap.parse_args(argv)
    driver.announce_corpus(args.corpus)

    # Each case: the file, its driver arguments, and what its exit must be.
    cases = [(song, [song], LOAD) for song in driver.find_songs(SYNTHETIC)]
    cases += [(song, [song], REFUSE) for song in driver.find_songs(LEGACY)]
    for fixture in driver.find_songs(MAIN_KEYS):
        name = os.path.basename(fixture)
        if name.startswith("SONG_"):
            cases.append((fixture, [fixture], LOAD))
        else:  # SYNTH_… or KIT_…, a preset
            kind = name.split("_", 1)[0]
            cases.append((fixture, ["--preset", fixture, kind, "1"], LOAD))
    # #5425's layered songs as its firmware saved them; its kit names drums by position, a form only the upgrader reads
    for fixture in driver.find_songs(UPSTREAM_5425):
        if (
            os.path.basename(fixture) != "KIT_LAYERED.XML"
            and os.path.dirname(fixture) == UPSTREAM_5425
        ):
            cases.append((fixture, [fixture], LOAD))
        elif os.path.basename(fixture) == "KIT_LAYERED.XML":
            cases.append((fixture, [fixture], REFUSE))
    if os.path.isdir(args.corpus):
        cases += [(song, [song], EITHER) for song in driver.find_songs(args.corpus)]
        beside = os.path.dirname(os.path.normpath(args.corpus))
        for folder, kind in (("SYNTHS", "SYNTH"), ("KITS", "KIT")):
            presets = os.path.join(beside, folder)
            if os.path.isdir(presets):
                # In a song of the default tick magnitude, and of another: a new sound's defaults follow it.
                for preset in driver.find_songs(presets):
                    cases.append((preset, ["--preset", preset, kind, "1"], EITHER))
                    cases.append(
                        (
                            f"{preset} (tick magnitude 2)",
                            ["--preset", preset, kind, "2"],
                            EITHER,
                        )
                    )

    ok = fail = 0
    results = driver.run_all(
        args.binary,
        "model_decode_diff",
        [arguments for _, arguments, _ in cases],
        args.timeout,
        args.wrapper,
        args.jobs,
    )
    for (song, _, expect), r in zip(cases, results):
        if expect == REFUSE and r.returncode == 1:
            print(f"OK(refused) {song}")
            ok += 1
        elif expect != REFUSE and r.returncode == 0:
            print(f"OK      {song}")
            ok += 1
        elif expect == EITHER and r.returncode == 1:
            print(f"skip(load) {song}")
        else:
            print(r.stderr, end="" if r.stderr.endswith("\n") else "\n")
            print(f"FAIL(rc={r.returncode}) {song}")
            fail += 1
    print("=" * 60)
    print(f"OK={ok} FAIL={fail}")
    if not ok and not fail:
        print("FAIL: nothing was checked")
        return 77
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
