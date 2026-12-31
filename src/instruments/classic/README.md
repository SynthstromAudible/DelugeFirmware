# deluge_instruments_classic

The Deluge synth as an instrument plugin (L3), on the fixed-point (q31) backend: its state composed of its
components' states (`composed_state.h`, `sound_state.h`, `flat_sound_state.h`), its params, setting rows and pages
(`params.cppm`, `engine_params.h`, `setting_rows.h`, `pages.h`), its cables and mod matrix (`cables.h`,
`cable_acceptance.h`, `mod_matrix.h` — the `deluge.mod_matrix/1` extension), its file codec and the names files use
(`codec.h`, `cable_codec.h`, `naming.h`, `element_names.h`, `route_key.h`, `set_layout.h`, `schema/`), the edits to a
sound's record (`record_edit.h`), what its voices read each block (`block_facts.h`) and its voice pool
(`voice_pool.h`). `deluge_synth.h` is the plugin. `deluge.instruments.classic.drawing` (`drawing.cppm`, `drawing/`) is
its drawing data: the waveform and cycle a source draws and the FM operator boxes, with the frame cache they render
through; the UI's views import it. This glue builds Thumb on the device.

## The render tier

`audio/` (`deluge_instruments_classic_audio`) is what a sound renders with, built ARM: the `Fixed` backend, the
sources, engines and voicing, the voice kernel, the matrix and the modulation. It is private to the instrument
(`audio/README.md`).

## Public modules

`deluge_instruments_classic_public` holds what the host, the UI and the save format may import of the instrument
(nothing else of it is theirs to name):

- `deluge.instruments.classic.types` (`types.cppm`, `types/`): its words: the oscillator types, the synth modes,
  polyphony, the LFO and sample repeat types, the MIDI characteristics a voice keeps, and the sound's counts (sources,
  envelopes, modulators, unison parts, LFO slots, bend ranges).
- `deluge.instruments.classic.state` (`state.cppm`, `state/`): its persistent state, what the codec writes and the
  model reads: each source's (`:source`), each engine's (`:engine`), the voicing's (`:voicing`), and the envelopes'
  (`:envelope`) and LFOs' (`:lfo`) settings.
- `deluge.instruments.classic.params` (`params.cppm`): its params: the ids (pinned forever), the table and its rows'
  saved names, the patched and unpatched blocks, and where the runtime keeps each param. The rows of the runtime's
  collections by kind and index, which span the instrument's table and the host chain's, are the host's
  (`src/host/params/rows.h`).
- `deluge.instruments.classic.patch` (`patch.cppm`, `patch/`): its patching words: the sources a cable starts at
  (`:source`), and a cable's target, polarity and record (`:cable`).

Rules:
- The public modules name no runtime: only `plugin/types/`, the effects' param rows (`effects/param_row.h`,
  `effects/params.h`, `effects/param_fragment.h`), their own partitions and `deluge.dsp.core`. In
  `scripts/layers.toml`, `classic-public-no-runtime` is that allowlist over what each file names directly, and
  `classic-public-reaches-no-runtime` the transitive guard: nothing they reach is the synth, the legacy runtime, the
  host, the project model or the UI.
- Include only `plugin/`, `effects/`, `serialization/`, `base/numeric/`, `base/text/`, the `synth/` and `dsp/`
  files its `scripts/layers.toml` row names one by one, and the standard library. The glue imports the render
  tier's modules (`audio/backend.cppm`, `audio/engine_table.cppm`, `audio/voicing.cppm`) and includes the param
  runtime's numbering (`modulation/params/param.h`), which the drawing data's param ids come from.
- Outside `src/instruments/classic`, nothing includes or imports `audio/` (`classic-audio-private`).
- Only instruments include `synth/`, and no instrument includes another: a piece both instruments need moves down
  into `synth/` or `dsp/` (`docs/dev/code_layout_north_star.md`).
- Param ids are pinned forever by `tests/unit/instruments/classic/params_spec.cpp`: an id never changes, is never
  reused, and a new param appends.
