# Songs as the firmware saves them with param layers

Each file here is the firmware's own save (`paramLayers` 2) of the #5425 song of the same name in
`tests/fixtures/upstream_5425`, written by the host build's song save and changed in nothing after. The model's specs
read them to check that a decoded song writes its param state as the firmware does (`document_params_spec`).

| File | What its params hold |
| --- | --- |
| `SYNTH_LAYERED.json` | a synth's baseline tags, clip lanes with automation, a lane past 32 bits |
| `CABLES_LAYERED.json` | cables of both polarities, a depth route (`depthControlledBy`), an `absent` route |
| `MIDI_LAYERED.json` | a MIDI track's CC baselines (`presetMidiValues`) and its clips' `midiParams` |
| `AUDIO_LAYERED.json` | an audio track's baselines and its clip's `params` |
| `TEMPO_LAYERED.json` | the song's `songParams`, its tempo automated |

The kit song is missing: its drums' samples are not on the host build's card, so its load fails.

## Making them again

From a host build (`./dbt test unit` configures it), for each song:

    JSON_DUMP=tests/fixtures/layered_saves/SYNTH_LAYERED.json GOLDEN_SCENARIO=json_roundtrip \
        DRV_ARGS=tests/fixtures/upstream_5425/SYNTH_LAYERED.XML DRV_DIRECT=1 build/cargo-harness/harness/golden_vt_render

A change to what the firmware saves changes these files; remake them in the change that does it.
