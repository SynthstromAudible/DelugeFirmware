# Songs and a preset saved by #5425's firmware

Every XML file here is the bytes upstream #5425's firmware wrote (branch `upstream-pr/5425` at `9bdd98940`, its image
built by `tools/build_upstream_image.py 9bdd98940 .superpowers/estate/emu/upstream-5425-9bdd98940.elf`), saved in
delugemu by the scripts in `tests/ui-scripts/upstream-5425-save` and read off the card with mtools. Nothing here is
edited after #5425 saved it: the plan a2 readers (`docs/superpowers/plans/2026-12-11-p5-layers-a2-read-5425.md`) are
tested against #5425's own output.

| File | Script | What it holds |
| --- | --- | --- |
| `SYNTH_LAYERED.XML` | u01, then u07 | a synth in two clips: automated `volumePostFX` and `lpfFrequency` lanes, and the second clip's `lpfResonance` past 32 bits (`1:w000000017FFFFFFF`) |
| `KIT_LAYERED.XML` | u02 | a kit of sound drums: kit params, row params, a row's automation |
| `MIDI_LAYERED.XML` | u06 | a MIDI track's automated CCs (`valueLayered`) and its `presetMidiValues` |
| `CABLES_LAYERED.XML` | u03, then u08 | cables of both polarities, a depth route (`depthControlledBy`), and in the second clip that route `absent="1"` with its depth cable kept |
| `AUDIO_LAYERED.XML` | u04 | an audio clip's params |
| `TEMPO_LAYERED.XML` | u05 | the song's tempo automated (`songParams tempo`) |
| `MIDI/MIDI_LAYERED.XML` | u06 | the MIDI track saved as a preset from its clip: `presetMidiValues` (a preset carries #5425's `4.1.0-alpha` floor, not `c1.4.0`) |

Each song's root says `earliestCompatibleFirmware="c1.4.0"`. The save browser offers a new name (`<NAME> 2.XML`,
the preset `MIDI1.XML`); the file is renamed here and changed in nothing else.

## Making them again

    python3 tests/fixtures/upstream_5425/make_sources.py .superpowers/emu-card/upstream-5425-src
    tools/ui_flows.py run --backend emu --build $ELF --out $RUN/first --save-card $CARDS tests/ui-scripts/upstream-5425-save/u0[1-6]*
    # the first pass's synth and cables, edited in #5425's own grammar, on a card of their own
    python3 tests/fixtures/upstream_5425/make_sources.py --edit $SAVED .superpowers/emu-card/upstream-5425-edit
    cp -r .superpowers/emu-card/upstream-5425-src/SAMPLES .superpowers/emu-card/upstream-5425-edit/
    tools/ui_flows.py run --backend emu --build $ELF --out $RUN/edit --save-card $CARDS tests/ui-scripts/upstream-5425-save/u0[78]*

with `$ELF` #5425's image, `$CARDS` a directory outside both runs that keeps each leg's card as `<leg>.img`, and
`$SAVED` a directory holding u01's and u03's saves under `SONGS/`. `make_sources.py`
says what each source holds and why: the first pass starts from the render songs
(`tests/golden/render/songs/make_render_song.py`) in the format before #5425; what no such file can hold (a `w` value,
an `absent` route) the second pass writes into #5425's own save, for #5425 to load and save again.
