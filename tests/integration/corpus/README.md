# Corpus runners (host)

Each `<name>_run.py` here sweeps the song corpus (and the committed songs and presets beside it) through
golden_vt_render, one song per run through `tests/integration/corpus/driver.py`, and judges each run itself; its registry entry names it with
`runner = "corpus"` and `corpus_runner = "<name>"`. What a runner compares with lives under `tests/golden/<consumer>/`
(`tests/golden/README.md`).

## Song serialization round-trip (`tests/integration/corpus/songs_run.py`)

It pins the *serialization behaviour* of `Song` (the project model is described in
[docs/dev/project_model_extraction.md](../../../docs/dev/project_model_extraction.md)), so any accidental change to
what gets written to disk is caught.

### What it checks — the canonical fixed point

`Song::writeToFile` does not reproduce the input byte-for-byte (it upgrades
legacy → modern format, fills defaults, normalises order). So the invariant is a
fixed point, not "output == input":

```
gen1 = save(load(original))
gen2 = save(load(gen1))
require gen1 == gen2            # the driver asserts this ("settled")
fixture = sha256(gen1)          # committed in tests/golden/songs/fixtures.json
```

The committed hash is the regression anchor: a refactor that changes serialized
output breaks it and must be justified + re-baselined.

### How it runs

`song_roundtrip` is a host driver (tests/integration/scenarios/drivers/): golden_vt_render runs it on the
booted app as the `song_roundtrip` scenario, one song per run, from the state the driver's own process once
started in (no current song, the random streams at their seeds, the settings unread). The song is read from the
host file and loaded through the Value tree beside the booted one; view selection is cleared before save. It
emits `gen1`; the runner hashes it (SHA-256) and compares to `tests/golden/songs/fixtures.json`.

```sh
./dbt test -n song-roundtrip                                 # build golden_vt_render
export DELUGE_SONG_CORPUS=~/path/to/SONGS                    # your songs dir (BYO, see below)
python3 tests/integration/corpus/songs_run.py                # check fixtured songs (exit 1 on regression)
./dbt test --update song-roundtrip                           # re-record (builds first; tests/README.md)
python3 tests/integration/corpus/songs_run.py --filter Bass  # subset (substring on path)
./dbt test song-roundtrip                                    # same, as the registry gate
```

In check mode the runner iterates the **committed fixtures** (the contract) and
verifies each song that's present locally; a song that no longer settles to its
committed hash is a `REGRESS` (exit 1). Songs not present locally are `ABSENT`
(skipped). A driver exit means: `0` settled · `1` load error · `3` fixed-point
mismatch.

### Corpus is bring-your-own (out-of-repo)

Only the **hashes** (`tests/golden/songs/fixtures.json`) are committed; the songs stay out-of-repo
(privacy/licensing). `driver.py` chooses the corpus every runner here reads (and the shell runners under
`tests/unit/project/*/run_corpus.sh`, through `python3 tests/integration/corpus/driver.py corpus`):

1. `--corpus <dir>`, or `$DELUGE_SONG_CORPUS`, when given;
2. else, with `DELUGE_SONG_CORPUS_RAW=1`, the card backup's raw XML songs (`$DELUGE_BACKUP/SONGS`, else
   `~/Deluge Backup/SONGS`). Forms only `tools/deluge-upgrade` reads are refused at load there, so such a run checks
   refusals, not the gates' corpus;
3. else the **upgraded corpus**: the backup run through `tools/deluge-upgrade`, at `UPGRADED_CORPUS` in `driver.py`
   (under the main checkout's `.superpowers/estate/`; a worktree finds its main checkout's). A regenerated corpus is a
   new dated folder: change that one constant.

Each runner prints `CORPUS <path> (<source>)` before it starts, so a log says which corpus it read.
Fixtures are keyed by path **relative to the corpus root**, so anyone with the
same songs at the same relative layout can verify the exact same hashes.

Fixtured songs that are not present are *ABSENT* and skipped, so CI and contributors
without the corpus still check the committed synthetic songs, while the gate protects
anyone who has the rest.

### The ARM-NEON oracle

x86 runs SIMDe; firmware runs NEON. Fixtures are only trustworthy if both agree
(serialization is mostly integer/string formatting, so divergence is unlikely —
but it's cheap insurance against width/format bugs):

```sh
./dbt test -n golden-synth-arm                         # the qemu-arm build of golden_vt_render
python3 tests/integration/corpus/songs_run.py --binary <that build's golden_vt_render> \
    --wrapper 'qemu-arm -L /usr/arm-linux-gnueabihf -cpu cortex-a9'
```

### Adding coverage

`tests/golden/songs/fixtures.json` maps each settled song (path relative to the corpus root)
to its `gen1` SHA-256. To add coverage: put songs in your corpus dir and run
`./dbt test --update song-roundtrip` (it walks the corpus, runs the driver, and writes a fixture for every
song that settles; songs that don't settle are skipped, a fixtured song your corpus lacks keeps its fixture, and a
fixtured song that no longer settles fails the update). Aim for
spread across formats (legacy tag-format **and** modern attribute-format),
firmware versions, and features (synth/kit/MIDI/CV, arrangement, automation,
scales). Re-recording after an intended change is the same command.

### Synthetic fixtures (committed, for rare structures)

Some structures never appear in a given BYO corpus (e.g. a **sync-scale clip**),
so a read for them would be golden-blind. For those, commit a small,
privacy-clean hand-authored song under `tests/golden/songs/synthetic/`. Its fixture key
is prefixed `synthetic/` and resolves against `tests/golden/songs/` rather than the
corpus, so it is **always present** — it runs (and gives real coverage) even in
CI with no corpus, instead of *Skipped*. `./dbt test --update song-roundtrip` re-records these alongside
the corpus. To make one: author a minimal song that exercises the structure, run
it through the driver until it *settles* (exit 0), commit the emitted `gen1`, and
re-record it with `./dbt test --update song-roundtrip` (or add its `gen1` SHA-256 under a `synthetic/<name>.XML` key).

### Legacy fixtures (committed, refused at load)

A form that only released firmware wrote is converted by `tools/deluge-upgrade`, and the firmware refuses it with a
load error instead of loading it half-read. `tests/golden/songs/legacy/` holds one small song per such form;
model-decode-diff requires each to be refused (driver exit 1), never loaded or frozen on.
