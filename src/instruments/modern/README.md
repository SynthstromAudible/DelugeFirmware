# The modern instrument

A plugin instrument (L3) of float engine rows over a shared voice pool, by tier: layers of engine rows, each playing
its voices in a pool the instrument allocates by the layer's polyphony, behind the instrument interface.

- `state.cppm` — `deluge.instruments.modern.state` (library `deluge_instruments_modern_state`): the instrument's
  state, its structure: the layers, each one's engine row and sound, key and velocity ranges, polyphony, table paths,
  matrix cables, LFO and envelope kinds and post-sum slot chain; the voice priority; and the param ids its layers
  publish beside their rows'. It picks code and memory; continuous values are params. A library of its own because
  the render tier and the glue both import it.
- `audio/` — the render tier (ARM, the library flags): its matrix, voice pool, engine rows and layers
  (`audio/README.md`). The engine set's layer run and generation (`EngineRun`, `EngineGeneration`: warp, Wavetable FM,
  resonator) are instantiated once, in its ARM unit (`audio/layers/engines.cpp`).
- The glue (library `deluge_instruments_modern`):
  - `instrument.cppm`, `instrument/` — `deluge.instruments.modern.instrument`: the instrument (`Instrument<H,
    Rows…>`; `ModernInstrument<H>` is the engine set the device and the CLAP plugin build) and its slot-chain edits.
  - `codec.cppm`, `codec/` — `deluge.instruments.modern.codec`: the state as a value, its save and load: each row's
    sound (one `RowCodec<R>` per row), a row sound's tone, a layer's cables, LFOs and envelopes by the names files
    hold, and the layers.
  - `drawing.cppm`, `drawing/` — `deluge.instruments.modern.drawing`: what each engine draws on the screen, by param
    (placed in SDRAM: `scripts/layers.toml`).

Rules:
- The state includes only the plugin types and `effects/slot_state.h`, and imports only the render tier's matrix and
  the standard library. It learns how many tables a row reads from its rows, so it never imports them.
- The render tier never includes or imports `serialization`: it reads the state, and a row's save and load are the
  codec's (`scripts/layers.toml`, rule `instruments-modern-audio-no-serialization`).
- The glue may include `serialization`, `plugin/plugin.h` and the DSP library besides (`scripts/layers.toml`,
  library `instruments-modern`).
- Tiers: activate, deactivate and set_state run on the interaction tier and allocate through the host; set_state
  builds the next generation (its pools and leases, `audio/layers/generation.cppm`) and hands it to the audio tier,
  which takes it at its next block edge; the replaced generation is retired on the interaction tier.
- No instrument includes or imports another (`docs/dev/code_layout_north_star.md`).
