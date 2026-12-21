# deluge_instruments_float

The float instrument (L3): layers of float engine rows, each playing its voices in a pool the instrument allocates by
the layer's polyphony, behind the instrument interface (`float_instrument.h`). Its state (`state.h`) is its
structure — layers, their engines and ranges, polyphony, their slot chains — which picks code and memory; continuous
values are params. It holds a layer's params, cables and LFOs (`matrix.h`), its notes (`notes.h`), its slot-chain
edits (`slot_edits.h`), the engine rows (`engine_row.h`, `rows/`: resonator, warp, Wavetable FM) and the state's
codec (`codec.h`).

Rules:
- Include only `plugin/`, `synth/`, `dsp/`, `base/`, `serialization/`, `effects/`, `clap/host.h` and the standard
  library (`scripts/layers.toml`).
- Tiers: activate, deactivate and set_state run on the interaction tier and allocate through the host; set_state
  builds the next generation (its pools and leases, `generation.h`) and hands it to the audio tier, which takes it
  at its next block edge; the replaced generation is retired on the interaction tier.
- No instrument includes another (`docs/dev/code_layout_north_star.md`, which names this instrument's home
  `instruments/modern/`).
