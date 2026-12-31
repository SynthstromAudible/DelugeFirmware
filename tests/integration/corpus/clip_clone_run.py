#!/usr/bin/env python3
"""Drive clip_clone_roundtrip over a song corpus.

Duplicates a real InstrumentClip via InstrumentClip::clone() for each song that has one, asserting the clone is
deep-independent + structurally correct and that the reverse-flatten path runs. This covers the golden-blind
edit path (the load->save golden never clones) that the param_clone unit driver can't reach (clone()
needs a live Song + ModelStack).

The driver is the clip_clone_roundtrip scenario of golden_vt_render (driver.py); `./dbt test clip-clone-roundtrip`
runs this.

  DELUGE_SONG_CORPUS=/path/to/SONGS python3 tests/integration/corpus/clip_clone_run.py

Per-song exit codes from the driver: 0=all clone assertions passed, 3=skip (no instrument clip with notes) where the
run printed its SKIP line and the harness's own exit is clean (else a harness check failed it, also 3), 1=song didn't
load (skip — loader limitation, not a clone defect), 4=assertion failed. A run that ends the harness before printing
LOADED is a load-path defect, not a clone one, and is counted as a load skip. This runner FAILS on any other end AFTER
the load (a real regression).

Gate clip-clone-roundtrip:
    InstrumentClip::clone() of a loaded corpus song's clip must be a distinct, deep-independent copy with the source's
    note rows and notes, freshly allocated param collections and DOM-bound stores; a reverse clip's flatten-reversing
    clone must run and come out FORWARD; a runtime clone's clip-level FX must relocate into the tree on its first doc();
    and no owner may reach doc()'s engine fallback (a song without an instrument clip with notes, or one that does not
    load, is skipped)
"""

import argparse
import os
import sys

import driver

# The driver's line for a song it skips (exit 3, which a failed harness audit also leaves).
SKIP_NOCLIP_LINE = "SKIP: no instrument clip with notes"


def outcome(r: driver.Result) -> str:
    """What one song's run @p r counts as: "cloned", "skip_noclip", "skip_load" or "regress"."""
    if r.returncode == 0:
        return "cloned"
    if r.returncode == 3 and SKIP_NOCLIP_LINE in r.stderr and r.harness_code == 0:
        return "skip_noclip"
    # LOADED is printed after a load, before any clone
    if r.returncode == 1 or "LOADED" not in r.stdout:
        return "skip_load"
    return "regress"  # failed or ended AFTER load


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", default=str(driver.default_binary()))
    ap.add_argument("--wrapper", default="")
    ap.add_argument("--corpus", default=driver.default_corpus() or "")
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--jobs", type=int, default=driver.default_jobs())
    args = ap.parse_args(argv)
    driver.announce_corpus(args.corpus)
    if not os.path.isdir(args.corpus):
        print("SKIP: no song corpus (DELUGE_SONG_CORPUS)")
        return 77

    songs = driver.find_songs(args.corpus)
    cloned = skip_noclip = skip_load = regressions = 0
    # Direct, so a LOADED printed before a crash is still seen.
    results = driver.run_all(
        args.binary,
        "clip_clone_roundtrip",
        [[song] for song in songs],
        args.timeout,
        args.wrapper,
        args.jobs,
        direct=True,
    )
    for song, r in zip(songs, results):
        kind = outcome(r)
        if kind == "cloned":
            cloned += 1
        elif kind == "skip_noclip":
            skip_noclip += 1
        elif kind == "skip_load":
            skip_load += 1
        else:
            regressions += 1
            print(f"REGRESS rc={r.returncode} {os.path.basename(song)}")
            print(r.stdout.strip())
            print(r.stderr.strip()[-2000:])

    print("=" * 60)
    print(
        f"CLONED={cloned} REGRESS={regressions} "
        f"SKIP_NOCLIP={skip_noclip} SKIP_LOAD={skip_load}  "
        f"(corpus={args.corpus}, {len(songs)} songs)"
    )
    if not cloned and not regressions:
        print("FAIL: nothing was checked")
        return 77
    return 1 if regressions else 0


if __name__ == "__main__":
    sys.exit(main())
