#!/usr/bin/env bash
#
# A golden fixture's card tree (SONGS/…, SAMPLES/…), its song in the firmware's current form. Prints the tree's path as
# the last line of stdout (everything else goes to stderr); src/platform/device/src/storage/sd_image.rs runs this for
# every scenario that boots a fixture.
#
# Two layers, both under $DELUGE_GOLDEN_DIR:
#   <fixture>_proj               the song as the backup holds it, with its samples (rebuilt from the backup when absent)
#   <fixture>_upgraded/<stamp>/  that tree with its song upgraded by tools/deluge-upgrade (the samples hard-linked):
#                                the firmware reads only the current form. <stamp> hashes the upgrader binary and the
#                                original song, so worktrees whose upgraders differ each get their own tree, and a
#                                changed upgrader makes a new one.
#
# Env:
#   FIXTURE             cordae | highsiderr | icoustic    (default: cordae)
#   DELUGE_GOLDEN_DIR   where the project tree goes        (default: ~/.cache/deluge-golden)
#   DELUGE_BACKUP       the "Deluge Backup" root           (default: ~/Deluge Backup)
#
set -euo pipefail

GOLDEN_DIR="${DELUGE_GOLDEN_DIR:-$HOME/.cache/deluge-golden}"
BACKUP="${DELUGE_BACKUP:-$HOME/Deluge Backup}"

FIXTURE="${FIXTURE:-cordae}"
case "$FIXTURE" in
cordae)     SONG_DIR="$BACKUP/SONGS/problem_songs/Cordae";                 SONG_XML="Cordae.XML" ;;
highsiderr) SONG_DIR="$BACKUP/SONGS/problem_songs/highsiderr_drum_stealing"; SONG_XML="06 Ilove Techno Song_Final_2.XML" ;;
icoustic)   SONG_DIR="$BACKUP/SONGS/problem_songs/IcousticFeb19";          SONG_XML="Grunnmur 58 Nobass 14 Comm-Test.XML" ;;
*) echo "unknown FIXTURE='$FIXTURE' (cordae|highsiderr|icoustic)"; exit 2 ;;
esac

PROJ="$GOLDEN_DIR/${FIXTURE}_proj"

# Rebuild the fixture's project tree from the backup. The backup stores the song's samples in a
# flat folder next to the song, with '/' replaced by '_' in the names (e.g. SAMPLES/DRUMS/Kick/
# Kick 21.wav -> Cordae/DRUMS_Kick_Kick 21.wav); reverse that into a normal SD-card tree. Built beside $PROJ and renamed
# into place, so a run that finds $PROJ finds it whole.
reconstruct_project() {
	[ -f "$SONG_DIR/$SONG_XML" ] || { echo "ERROR: '$SONG_DIR/$SONG_XML' not found (set DELUGE_BACKUP/FIXTURE)" >&2; exit 2; }
	# Collected samples live in the single subfolder next to the song (mangled '/'->'_' names).
	local sub; sub="$(find "$SONG_DIR" -mindepth 1 -maxdepth 1 -type d | head -1)"
	echo "reconstructing project from '$SONG_DIR' -> $PROJ" >&2
	mkdir -p "$GOLDEN_DIR"
	local tmp; tmp="$(mktemp -d "$GOLDEN_DIR/.${FIXTURE}_proj.XXXXXX")"
	BUILDING="$tmp"
	mkdir -p "$tmp/SONGS"
	cp "$SONG_DIR/$SONG_XML" "$tmp/SONGS/$SONG_XML"
	local ref rel mangled src ok=0 miss=0
	while IFS= read -r ref; do
		rel="${ref#SAMPLES/}"; mangled="${rel//\//_}"; src="$sub/$mangled"
		if [ -f "$src" ]; then
			mkdir -p "$tmp/$(dirname "$ref")"; cp "$src" "$tmp/$ref"; ok=$((ok+1))
		else
			echo "  WARN missing sample: $src" >&2; miss=$((miss+1))
		fi
	# Both attributes matter: `fileName=` covers kit/synth sample refs, `filePath=` covers audioClip
	# recordings. Grepping only fileName= would silently drop the audio-clip refs (36 in the icoustic
	# fixture), leaving those samples absent from the reconstructed project — quietly shrinking what
	# the golden render actually exercises.
	done < <(grep -hoE '(fileName|filePath)="[^"]*"' "$SONG_DIR/$SONG_XML" \
		| sed -E 's/^(fileName|filePath)="//; s/"$//' | sort -u)
	echo "  samples: $ok copied, $miss missing" >&2
	rename_into_place "$tmp" "$PROJ"
	BUILDING=""
}

# Renames the directory $1 to $2, or discards $1 when another run has made $2 first: a rename onto a directory that
# exists fails, rather than nesting this copy inside it.
rename_into_place() {
	python3 -c 'import os, sys; os.rename(sys.argv[1], sys.argv[2])' "$1" "$2" 2>/dev/null || rm -rf -- "${1:?}"
}

# The tree being built, removed if the run ends before renaming it into place (an error, or a kill).
BUILDING=""
trap '[ -n "$BUILDING" ] && rm -rf -- "${BUILDING:?}"' EXIT

# The SHA-256 of the files named, as one line of hex per file.
sha256() {
	if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi
}

# The upgraded tree: built once per stamp, beside the others, then renamed into place, so concurrent runs never see a
# half-built tree (the loser of a race discards its copy).
upgraded_tree() {
	local repo tool target stamp out tmp
	repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
	tool="$repo/tools/deluge-upgrade"
	(cd "$tool" && cargo build --release --quiet >&2)
	target="${CARGO_TARGET_DIR:-$tool/target}/release/deluge-upgrade"
	stamp="$(sha256 "$target" "$PROJ/SONGS/$SONG_XML" | cut -c1-64 | sha256 /dev/stdin | cut -c1-16)"
	out="$GOLDEN_DIR/${FIXTURE}_upgraded/$stamp"
	if [ ! -d "$out" ]; then
		mkdir -p "$GOLDEN_DIR/${FIXTURE}_upgraded"
		tmp="$(mktemp -d "$GOLDEN_DIR/${FIXTURE}_upgraded/.build.XXXXXX")"
		BUILDING="$tmp"
		cp -al "$PROJ/." "$tmp/" 2>/dev/null || cp -a "$PROJ/." "$tmp/"
		rm "$tmp/SONGS/$SONG_XML"
		"$target" "$PROJ/SONGS/$SONG_XML" --out "$tmp/SONGS" --card "$PROJ" --report "$tmp.report.json" >&2 \
			|| { echo "ERROR: deluge-upgrade could not upgrade $SONG_XML" >&2; rm -f "$tmp.report.json"; exit 2; }
		rm -f "$tmp.report.json"
		rename_into_place "$tmp" "$out"
		BUILDING=""
	fi
	echo "$out"
}

[ -d "$PROJ" ] || reconstruct_project
upgraded_tree
