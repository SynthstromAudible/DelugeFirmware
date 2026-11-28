#!/usr/bin/env bash
# The model-equality gate over the song corpus: builds the standalone driver in the host tree (configured by
# `./dbt test unit`) and runs it. The corpus is found as tests/integration/corpus/driver.py finds it:
# $DELUGE_SONG_CORPUS, else $DELUGE_BACKUP/SONGS, else ~/Deluge Backup/SONGS.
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
corpus=""
for candidate in "${DELUGE_SONG_CORPUS:-}" "${DELUGE_BACKUP:+$DELUGE_BACKUP/SONGS}" "$HOME/Deluge Backup/SONGS"; do
    if [[ -n "$candidate" && -d "$candidate" ]]; then
        corpus="$candidate"
        break
    fi
done
if [[ -z "$corpus" ]]; then
    echo "model-equality-corpus: no song corpus (set DELUGE_SONG_CORPUS)" >&2
    exit 77
fi
exec "$tree/unit/project/equality/Debug/model_equality" "$corpus"
