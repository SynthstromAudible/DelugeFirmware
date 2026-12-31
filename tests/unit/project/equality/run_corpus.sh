#!/usr/bin/env bash
# The model-equality gate over the song corpus: builds the standalone driver in the host tree (configured by
# `./dbt test unit`) and runs it. The corpus is the one tests/integration/corpus/driver.py chooses: DELUGE_SONG_CORPUS,
# else the raw XML backup with DELUGE_SONG_CORPUS_RAW=1, else the upgraded corpus.
#
# Gate model-equality-corpus:
#     every corpus song's model records survive a JSON round trip unchanged, proven by a driver built from the model and
#     serialization libraries only (the committed synthetic songs run in the host and ARM trees)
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
    echo "model-equality-corpus: configure the host tree first (./dbt test unit)" >&2
    exit 2
fi
cmake --build "$tree" --target model_equality --config Debug >/dev/null 9>&-
scratch="$(mktemp -d)"
trap 'rm -r -- "$scratch"' EXIT
cp "$tree/unit/project/equality/Debug/model_equality" "$scratch/"
exec 9>&-
# The corpus as tests/integration/corpus/driver.py chooses it: its path, then where it came from.
{ read -r corpus; read -r source; } < <(python3 "$repo/tests/integration/corpus/driver.py" corpus)
if [[ -z "$corpus" ]]; then
    echo "model-equality-corpus: no song corpus ($source: no directory; set DELUGE_SONG_CORPUS)" >&2
    exit 77
fi
echo "CORPUS $corpus ($source)"
"$scratch/model_equality" "$corpus"
