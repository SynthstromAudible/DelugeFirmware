#! /usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Write the card #5425's firmware loads to save this directory's fixtures.

    make_sources.py <out-dir>
    make_sources.py --edit <saved-dir> <out-dir>

The first writes <out-dir>/SONGS/{SYNTH,KIT,MIDI,CABLES,AUDIO,TEMPO}_LAYERED.XML in the format before #5425 (`c1.3.0`), with the
render songs' samples (tests/golden/render/songs/make_render_song.py) beside them. The scripts in
tests/ui-scripts/upstream-5425-save load each in #5425's firmware and save it under the name the save browser offers
(`<NAME> 2.XML`), so each fixture here is the file #5425 wrote: the source only decides what it holds.

    SYNTH_LAYERED   a synth in two clips: automated patched params (volume, the LPF) in the first, the LPF's resonance
                    at its minimum in one clip and its maximum in the other
    KIT_LAYERED     RS_KIT_FX, its rows by `drumIndex`: a kit of sound drums with kit params, row params and a row's
                    automation
    MIDI_LAYERED    RS_MIDI_CC's MIDI track alone: automated CCs (its script also saves the MIDI preset)
    CABLES_LAYERED  a synth in two clips with cables of both polarities and a depth cable on the LPF route
    AUDIO_LAYERED   RS_AUDIO_FX: an audio clip's params
    TEMPO_LAYERED   RS_STREAM with the song's tempo automated

What no file before #5425 can hold, the second form writes by hand, in #5425's own grammar, into the songs #5425 saved
from the first (<saved-dir>/SONGS/<NAME> 2.XML), for #5425 to load and save once more:

    SYNTH_LAYERED   the second clip's resonance a clip value past 32 bits (`1:w...`), which only a layered edit makes
    CABLES_LAYERED  the second clip's LPF route `absent`, keeping its depth cable: a route a clip lost while the routes
                    controlling its depth remain
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
MAKE_RENDER_SONG = REPO / "tests/golden/render/songs/make_render_song.py"


# The legacy automation string: the current value, then (value, position) per node, position bit 31 = interpolated
def lane(current: int, nodes: list[tuple[int, int]]) -> str:
    words = [current] + [w for value, pos in nodes for w in (value, pos | 0x80000000)]
    return "0x" + "".join(f"{w & 0xFFFFFFFF:08X}" for w in words)


def render_song(name: str, out: Path) -> str:
    """The text of the render generator's song @p name (its samples are written into @p out as well)."""
    subprocess.run(
        [sys.executable, str(MAKE_RENDER_SONG), str(out), "--song", name], check=True
    )
    path = out / "SONGS" / f"{name}.XML"
    text = path.read_text()
    path.unlink()
    return text


def set_attribute(xml: str, element_index: int, name: str, value: str) -> str:
    """@p xml with attribute @p name of the @p element_index-th <soundParams> set to @p value."""
    starts = [m.start() for m in re.finditer(r"<soundParams ", xml)]
    start = starts[element_index]
    end = xml.index(">", start)
    tag = re.sub(rf'\b{name}="[^"]*"', f'{name}="{value}"', xml[start:end])
    return xml[:start] + tag + xml[end:]


def two_clips_of_rsa(stream: str) -> str:
    """RS_STREAM with its second clip played by RSA too, so one synth has two clips."""
    return stream.replace(
        'instrumentPresetName="RSB"', 'instrumentPresetName="RSA"'
    ).replace(
        re.search(
            r"\t\t<sound presetName=\"RSB\".*?</sound>\n", stream, re.DOTALL
        ).group(0),
        "",
    )


def synth(stream: str) -> str:
    xml = two_clips_of_rsa(stream)
    xml = set_attribute(
        xml, 0, "volume", lane(0x4CCCCCA8, [(0x20000000, 0), (0x60000000, 768)])
    )
    xml = set_attribute(
        xml,
        0,
        "lpfFrequency",
        lane(0x40000000, [(0x40000000, 0), (0x10000000, 384), (0x70000000, 1152)]),
    )
    xml = set_attribute(xml, 0, "lpfResonance", "0x80000000")
    return set_attribute(xml, 1, "lpfResonance", "0x7FFFFFFF")


CABLES = """<patchCables>
					<patchCable source="velocity" destination="volume" amount="0x3FFFFFE8" polarity="bipolar" />
					<patchCable source="lfo1" destination="pitch" amount="0x10000000" polarity="unipolar" />
					<patchCable source="envelope2" destination="lpfFrequency" amount="{route}" polarity="bipolar">
						<depthControlledBy>
							<patchCable source="aftertouch" amount="0x30000000" polarity="unipolar" />
						</depthControlledBy>
					</patchCable>
				</patchCables>"""


def cables(stream: str) -> str:
    xml = two_clips_of_rsa(stream)
    old = re.search(r"<patchCables>.*?</patchCables>", xml, re.DOTALL).group(0)
    first = xml.index(old)
    second = xml.index(old, first + len(old))
    return (
        xml[:first]
        + CABLES.format(route="0x20000000")
        + xml[first + len(old) : second]
        + CABLES.format(route="0x00000000")
        + xml[second + len(old) :]
    )


def kit(fx: str) -> str:
    """RS_KIT_FX with its rows addressing drums by position (`drumIndex`), as #5425 reads them: `drumId` is ours."""
    xml = re.sub(r'(<sound name="RSD\d") id="\d"', r"\1", fx)
    return re.sub(
        r'drumId="(\d+)"', lambda m: f'drumIndex="{int(m.group(1)) - 1}"', xml
    )


def midi(cc: str) -> str:
    """RS_MIDI_CC with its MIDI track alone, so the clip view opens on a MIDI clip."""
    xml = re.sub(
        r"\t\t<sound presetName=\"RS[AB]\".*?</sound>\n", "", cc, flags=re.DOTALL
    )
    return re.sub(
        r"\t\t<instrumentClip instrumentPresetName=\"RS[AB]\".*?</instrumentClip>\n",
        "",
        xml,
        flags=re.DOTALL,
    )


def tempo(stream: str) -> str:
    # The tempo lane in hundredths of a BPM: a clip value (0x00A83A68) and a ramp up and back over the clip. The values
    # are arbitrary: the load keeps them as saved while the root's timePerTimerTick sets the tempo that plays
    automated = lane(
        0x00A83A68, [(0x00A83A68, 0), (0x01000000, 768), (0x00A83A68, 1536)]
    )
    return stream.replace(
        "\t<instruments>", f'\t<songParams tempo="{automated}" />\n\t<instruments>', 1
    )


# A clip value past the 32 bits a narrow value holds: 2^32 + 2^31 - 1
WIDE_RESONANCE = "1:w000000017FFFFFFF"

ABSENT_ROUTE = """
					<patchCable
						source="envelope2"
						destination="lpfFrequency"
						polarity="bipolar"
						absent="1">
						<depthControlledBy>
							<patchCable
								source="aftertouch"
								polarity="unipolar"
								amountLayered="1:30000000" />
						</depthControlledBy>
					</patchCable>"""


def nth(text: str, needle: str, n: int) -> int:
    at = -1
    for _ in range(n + 1):
        at = text.index(needle, at + 1)
    return at


def wide(saved: str) -> str:
    """#5425's SYNTH_LAYERED with its second clip's resonance past 32 bits."""
    at = nth(saved, 'lpfResonance="1:7FFFFFFF"', 0)
    return (
        saved[:at]
        + f'lpfResonance="{WIDE_RESONANCE}"'
        + saved[at + len('lpfResonance="1:7FFFFFFF"') :]
    )


def absent(saved: str) -> str:
    """#5425's CABLES_LAYERED with the LPF route absent from its second clip, its depth cable kept."""
    at = nth(saved, "</patchCables>", 1)
    end = saved.rindex("\n", 0, at)
    return saved[:end] + ABSENT_ROUTE + saved[end:]


def edit(saved: Path, out: Path) -> None:
    (out / "SONGS").mkdir(parents=True, exist_ok=True)
    for name, change in (("SYNTH_LAYERED", wide), ("CABLES_LAYERED", absent)):
        text = (saved / "SONGS" / f"{name} 2.XML").read_text()
        (out / "SONGS" / f"{name}.XML").write_text(change(text))


def main(argv: list[str]) -> int:
    if len(argv) == 3 and argv[0] == "--edit":
        edit(Path(argv[1]), Path(argv[2]))
        return 0
    if len(argv) != 1:
        print(__doc__.splitlines()[2].strip(), file=sys.stderr)
        return 2
    out = Path(argv[0])
    (out / "SONGS").mkdir(parents=True, exist_ok=True)
    # Each render song's samples go to the card itself
    stream = render_song("RS_STREAM", out)
    songs = {
        "SYNTH_LAYERED": synth(stream),
        "KIT_LAYERED": kit(render_song("RS_KIT_FX", out)),
        "MIDI_LAYERED": midi(render_song("RS_MIDI_CC", out)),
        "CABLES_LAYERED": cables(stream),
        "AUDIO_LAYERED": render_song("RS_AUDIO_FX", out),
        "TEMPO_LAYERED": tempo(stream),
    }
    for name, text in songs.items():
        (out / "SONGS" / f"{name}.XML").write_text(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
