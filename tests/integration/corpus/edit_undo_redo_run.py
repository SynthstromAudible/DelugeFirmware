#!/usr/bin/env python3
"""Edit undo/redo hook runner. Runs the edit_undo_redo driver over the BYO song corpus; the driver is
self-checking (exit 0 = pass, 1 = load error, 3 = a check failed), so there is no baseline to diff.

The driver is the edit_undo_redo scenario of golden_vt_render (driver.py); `./dbt test edit-undo-redo` runs this.

    export DELUGE_SONG_CORPUS=~/path/to/SONGS
    python3 tests/integration/corpus/edit_undo_redo_run.py

Gate edit-undo-redo:
    every reified Edit applied to a loaded corpus song must resolve through a live DOM address and come back exactly
    through the real undo and redo (ActionLogger::revert): the driver applies each Edit kind and checks the state after
    apply, undo and redo (self-checking; a song that does not load is skipped)
"""

import sys

import driver

# The legs that skip a song with nothing to check: each must reach its checks in some song of the corpus
LEGS = (
    "region-outside-playhead",
    "override-carries-value",
    "fallback-reads-model",
    "cc-bind-takes-model-base",
    "preview-levels-from-bases",
    "stutter-end-posts-base",
    "delete-empties-lane",
    "clear-reveals-clip-value",
    "new-cable-depth-plays",
    "seek-grab-carry-values",
    "relaunch-after-stop-seeks",
    "pingpong-unplayed-binds-reversed",
    "clone-binds-from-model",
    "undo-after-recorded-override",
    "host-paste-undo",
    "tempo-timing",
    "cc-make",
    "knob-move",
)


def main(argv=None):
    return driver.self_checking_sweep(
        "edit_undo_redo", argv, description=__doc__, legs=LEGS
    )


if __name__ == "__main__":
    sys.exit(main())
