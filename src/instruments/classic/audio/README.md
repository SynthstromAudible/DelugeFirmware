# The Deluge instrument's render tier

`deluge_instruments_classic_audio`: what a classic sound renders with, built ARM with the library flags on the device.
It is private to the instrument: the host and the UI reach it through the instrument's public modules only.

Its modules, each `<name>.cppm` with its partitions in `<name>/`:

- `deluge.instruments.classic.audio.backend`: the `Fixed` backend the tier is written over, the block values and
  source blocks, interpolation and the table rows' walks.
- `deluge.instruments.classic.audio.engine_table`: the engines a sound renders with, one row each (its state, its
  mode, whether it plays the slots), and their lookup by mode.
- `deluge.instruments.classic.audio.controls`: what a voice derives each block for an engine and a source: block and
  engine controls, source levels, pitch.
- `deluge.instruments.classic.audio.ports`: what the sources read the outside world through: sample playback, audio
  input and its ring, the DX7 voice, the live inputs and the pitch shifter.
- `deluge.instruments.classic.audio.sources`: the sources a unison part's two slots hold: virtual analog (its shapes
  are the `:va_shapes` partition), supersaw, wavetable, the DX7, the sample and the live input, and the source table
  and slot.
- `deluge.instruments.classic.audio.voicing`: how a note is voiced: the param view a voice reads, unison and its
  parts, the sound's config.
- `deluge.instruments.classic.audio.engines`: the engines over a voice's unison parts: the slot lifecycle (`:slot`),
  dual-source, FM, ring modulation, subtractive, the DX7 (`:dx7`), and the engine set, which names the engine that
  plays each row of the table.
- `deluge.instruments.classic.audio.modulation`: a voice's and a sound's envelopes and LFOs, plain state with member
  events: the envelope a program on dsp's fixed stepper (`dsp.fixed.envelope`), the LFO and its waves, and a synced
  LFO's tick arithmetic.
- `deluge.instruments.classic.audio.matrix`: the modulation matrix: each patched param's rules, the routing, the
  compiled program, the arithmetic, and the param planes and their pass.

And its family headers:

- `voice/`: the voice kernel and its inputs.

Rules:
- Its words are the instrument's public modules (`deluge.instruments.classic.types`, `.state`, `.patch`, `.params`)
  and the synth contracts (`deluge.synth.source`, `.engine`, `.voice`). It includes `dsp/`, `base/`, `plugin/`,
  `synth/`, `effects/saturation.h`, the three app headers below and the standard library
  (`scripts/layers.toml`, library `instruments-classic-audio`).
- Nothing outside `src/instruments/classic` includes or imports it (`classic-audio-private`): the legacy runtime's
  includes and imports, and the integration scenarios' that drive it, are counted in `scripts/layers_baseline.txt` and
  only fall.
- `classic-audio-boundary` allows only three app headers, reached through `src/deluge` on the tier's private include
  path: the param runtime's numbering (`modulation/params/param.h`), the lookup tables and the allocator interface.
  `classic-audio-no-definitions` keeps `definitions_cxx.hpp` out.
