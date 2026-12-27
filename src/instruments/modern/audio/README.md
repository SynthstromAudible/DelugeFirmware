# The modern instrument's render tier

Built ARM with the library flags on the device: `deluge_instruments_modern_matrix` and
`deluge_instruments_modern_audio`.

- `matrix.cppm`, `matrix/` — `deluge.instruments.modern.audio.matrix`: the modulation matrix. Its descriptors (a
  destination's space, the sources, a cable's shape), the program a layer's rules compile to, the LFOs and envelopes,
  the compiler (`compiler.cpp`, off the audio tier) and the evaluator (`evaluator.cpp`, once a block). Its own numbers
  (`:math`) are polynomials, so host and ARM compute the same values. It is a library of its own: the instrument's
  public state imports it.
- `pool.cppm`, `pool/` — `deluge.instruments.modern.audio.pool`: the voice pool: its stages, voices and tone, and the
  pool that runs them a bank of lanes at a time.
- `rows.cppm`, `rows/` — `deluge.instruments.modern.audio.rows`: the engine rows (warp, Wavetable FM, resonator), each
  a whole voice chain over the pool: its sound (the choices that pick code), its params, the per-part numbers it
  writes each block and the tables it reads. `:contract` is what a row is, and owns the most tables a row may read.
  A row's save and load are the instrument's codec (`../codec/`), not the row's.
- `layers.cppm`, `layers/` — `deluge.instruments.modern.audio.layers`: the layers as the render plays them.
  `:params`: a layer's own params (level, pan, depth slots, macros, LFO rates, the parts' gain, the envelopes') and its
  post-sum slots' param ids, both ways. `:destinations`: its mod-matrix destinations and the two programs its cables
  compile to (the parts' and the slots'). `:notes`: the notes held and the voices each plays. `:generation`: what a
  state builds to (each layer's pool, matrix and slot chain, its leases), built on the interaction tier and played on
  the audio tier, block by block.

Rules:
- Include only the DSP library, the plugin types and events, the effects library, the CLAP host header, the contract
  and the standard library, and import the instrument's state (`scripts/layers.toml`, library `instruments-modern-audio`).
- No file here includes or imports `serialization`: the render tier never saves or loads. What the effects carry
  for a slot (its own state tree) reaches it only through the effects library and the instrument's state.
