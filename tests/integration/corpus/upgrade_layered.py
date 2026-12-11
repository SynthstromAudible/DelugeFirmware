#!/usr/bin/env python3
"""A #5425 song the upgrader converts must load to exactly what the song itself loads to.

The upgrader (tools/deluge-upgrade) converts a song saved with param layers through the firmware's own reader (the
convert_layered scenario). For each song of tests/fixtures/upstream_5425 this converts it, then:

  - the converted file is a fixed point: its round trip (song_roundtrip) settles and saves what it holds;
  - it saves what the song saves: its round trip hashes as the song's own does. A kit's song is read with its rows
    by drum id (#5425 names them by position, which the firmware's reader does not read; the upgrader converts them).

Usage:
    python3 tests/integration/corpus/upgrade_layered.py

Gate upgrade-layered:
    each song #5425's firmware saved (tests/fixtures/upstream_5425), converted by the upgrader through the firmware's
    reader (the convert_layered scenario), must settle, save what it holds, and save what the song itself saves
"""

import os
import re
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import driver
import songs_run
import upgrade_run

ROOT = Path(__file__).resolve().parents[3]
FIXTURES = ROOT / "tests" / "fixtures" / "upstream_5425"
SONGS = (
    "SYNTH_LAYERED.XML",
    "KIT_LAYERED.XML",
    "MIDI_LAYERED.XML",
    "CABLES_LAYERED.XML",
    "AUDIO_LAYERED.XML",
    "TEMPO_LAYERED.XML",
)
TIMEOUT = 120


def with_drum_ids(xml: str) -> str:
    """@p xml with each kit row's drum named by id: the fixtures' drums are numbered from 1 in order."""
    return re.sub(
        r'drumIndex="(\d+)"', lambda m: f'drumId="{int(m.group(1)) + 1}"', xml
    )


# The clip a song opens on: view state, which a round trip (song_roundtrip) leaves out of what it saves
_OPEN_CLIP = re.compile(
    rb'"(?:beingEdited|selected)"\s*:\s*1\s*,?\s*|\b(?:beingEdited|selected)="1"\s*'
)


def opens_a_clip(document: bytes) -> bool:
    """Whether a song names the clip it opens on."""
    return _OPEN_CLIP.search(document) is not None


def main() -> int:
    binary = str(driver.default_binary())
    tool = upgrade_run.build_tool()
    failures = 0
    with tempfile.TemporaryDirectory() as scratch:
        scratch = Path(scratch)
        out = scratch / "out"
        ok, stderr = upgrade_run.upgrade_with_harness(
            tool, [FIXTURES / name for name in SONGS], out, Path(binary)
        )
        if not ok:
            print(f"UPGRADE-LAYERED FAIL the upgrader: {stderr.strip()}")
            return 1
        for name in SONGS:
            converted = out / Path(name).with_suffix(".json")
            if not converted.is_file():
                print(f"UPGRADE-LAYERED FAIL {name}: not converted")
                failures += 1
                continue
            rc, digest, tail = songs_run.run_driver([], binary, str(converted), TIMEOUT)
            if rc != songs_run.EXIT_SETTLED:
                print(
                    f"UPGRADE-LAYERED FAIL {name}: the converted song does not settle (rc={rc}: {tail})"
                )
                failures += 1
                continue
            if opens_a_clip((FIXTURES / name).read_bytes()) != opens_a_clip(
                converted.read_bytes()
            ):
                print(
                    f"UPGRADE-LAYERED FAIL {name}: the converted song does not open on the clip the song names"
                )
                failures += 1
                continue
            if digest != driver.save_digest(
                _OPEN_CLIP.sub(b"", converted.read_bytes())
            ):
                print(
                    f"UPGRADE-LAYERED FAIL {name}: the converted song saves other than it holds"
                )
                failures += 1
                continue
            reference = scratch / name
            reference.write_text(with_drum_ids((FIXTURES / name).read_text()))
            rc, expected, tail = songs_run.run_driver(
                [], binary, str(reference), TIMEOUT
            )
            if rc != songs_run.EXIT_SETTLED:
                print(
                    f"UPGRADE-LAYERED FAIL {name}: the song itself does not settle (rc={rc}: {tail})"
                )
                failures += 1
                continue
            if digest != expected:
                print(
                    f"UPGRADE-LAYERED FAIL {name}: converted {digest} but the song saves {expected}"
                )
                failures += 1
                continue
            print(f"UPGRADE-LAYERED OK {name}")
    print(f"UPGRADE-LAYERED {len(SONGS) - failures}/{len(SONGS)} OK")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
