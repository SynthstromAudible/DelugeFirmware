#!/usr/bin/env bash
# The clean-roundtrip gate over the song corpora: builds the standalone driver in the host tree (configured by
# `./dbt test unit`) and runs it on the song corpus tests/integration/corpus/driver.py chooses (DELUGE_SONG_CORPUS, else
# the raw XML backup with DELUGE_SONG_CORPUS_RAW=1, else the upgraded corpus); and on $DELUGE_LEGACY_CORPUS too when it
# is set (the files as the releases wrote them, before the upgrader).
#
# Gate clean-roundtrip-corpus:
#     the model read back from each corpus song's clean save equals the model the legacy decoder read from the file,
#     but for the fields the clean load clamped (printed); a second clean save reads back the same; and every output
#     of the song, taken out as a preset, does the same (the committed synthetic songs run in the host and ARM trees);
#     and the streaming backend writes the song's and each preset's clean save byte for byte as the tree does, and
#     reads it back, at chunks of 4096 and of 3 bytes, to the tree's record and report (each song's peak printed)
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)"
tree="$repo/build/test-host"
# The gates run side by side and build and read the one host tree: the driver is built and copied out in one exclusive
# hold of the tree's build lock, as dbt's builds hold it (scripts/tasks/test_builds.py; no flock: macOS, unlocked),
# and the copy runs without the lock, so no build relinks what runs and nothing waits for the corpus. The lock's
# descriptor is closed in the build, so nothing it leaves running (a compiler cache's server) keeps the tree locked.
if [[ -d "$tree" ]] && command -v flock >/dev/null; then
    exec 9>>"$tree/.build.lock"
    flock 9
fi
if [[ ! -f "$tree/build.ninja" ]]; then
    echo "clean-roundtrip-corpus: configure the host tree first (./dbt test unit)" >&2
    exit 2
fi
cmake --build "$tree" --target clean_roundtrip --config Debug >/dev/null 9>&-
scratch="$(mktemp -d)"
trap 'rm -r -- "$scratch"' EXIT
cp "$tree/unit/project/clean/Debug/clean_roundtrip" "$scratch/"
exec 9>&-
# The corpus as tests/integration/corpus/driver.py chooses it: its path, then where it came from.
{ read -r corpus; read -r source; } < <(python3 "$repo/tests/integration/corpus/driver.py" corpus)
if [[ -z "$corpus" ]]; then
    echo "clean-roundtrip-corpus: no song corpus ($source: no directory; set DELUGE_SONG_CORPUS)" >&2
    exit 77
fi
echo "CORPUS $corpus ($source)"
corpora=("$corpus")
if [[ -n "${DELUGE_LEGACY_CORPUS:-}" && -d "$DELUGE_LEGACY_CORPUS" && "$DELUGE_LEGACY_CORPUS" != "$corpus" ]]; then
    corpora+=("$DELUGE_LEGACY_CORPUS")
fi
# The presets beside each song corpus: its SYNTHS and KITS folders.
roots=()
for songs in "${corpora[@]}"; do
    roots+=("$songs")
    for folder in SYNTHS KITS; do
        if [[ -d "$(dirname "$songs")/$folder" ]]; then
            roots+=("$(dirname "$songs")/$folder")
        fi
    done
done
"$scratch/clean_roundtrip" "${roots[@]}"
