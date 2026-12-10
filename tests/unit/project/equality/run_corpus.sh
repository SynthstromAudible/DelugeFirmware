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
if [[ ! -f "$tree/build.ninja" ]]; then
    echo "model-equality-corpus: configure the host tree first (./dbt test unit)" >&2
    exit 2
fi
# The gates run side by side and build the one host tree: each build holds the tree's build lock, as dbt's ctest
# gates' builds do (scripts/tasks/task-test.py's tree_build; no flock: macOS, unlocked).
build=(cmake --build "$tree" --target model_equality --config Debug)
if command -v flock >/dev/null; then
    flock "$tree/.build.lock" "${build[@]}" >/dev/null
else
    "${build[@]}" >/dev/null
fi
# The corpus as tests/integration/corpus/driver.py chooses it: its path, then where it came from.
{ read -r corpus; read -r source; } < <(python3 "$repo/tests/integration/corpus/driver.py" corpus)
if [[ -z "$corpus" ]]; then
    echo "model-equality-corpus: no song corpus ($source: no directory; set DELUGE_SONG_CORPUS)" >&2
    exit 77
fi
echo "CORPUS $corpus ($source)"
exec "$tree/unit/project/equality/Debug/model_equality" "$corpus"
