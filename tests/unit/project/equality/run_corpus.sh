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
# The gates run side by side and build and read the one host tree: the build holds the tree's build lock and the run
# holds it shared, as dbt's gates do (scripts/tasks/test_builds.py's tree_build and tree_hold; no flock: macOS,
# unlocked), so no build relinks the driver under its run.
build_lock=()
read_lock=()
if command -v flock >/dev/null; then
    build_lock=(flock -o "$tree/.build.lock")
    read_lock=(flock -s -o "$tree/.build.lock")
fi
${build_lock[@]+"${build_lock[@]}"} cmake --build "$tree" --target model_equality --config Debug >/dev/null
# The corpus as tests/integration/corpus/driver.py chooses it: its path, then where it came from.
{ read -r corpus; read -r source; } < <(python3 "$repo/tests/integration/corpus/driver.py" corpus)
if [[ -z "$corpus" ]]; then
    echo "model-equality-corpus: no song corpus ($source: no directory; set DELUGE_SONG_CORPUS)" >&2
    exit 77
fi
echo "CORPUS $corpus ($source)"
exec ${read_lock[@]+"${read_lock[@]}"} "$tree/unit/project/equality/Debug/model_equality" "$corpus"
