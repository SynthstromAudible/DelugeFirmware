# deluge_instruments_modern_matrix

The modern instrument's render tier, built ARM with the library flags on the device.

- `matrix.cppm`, `matrix/` — `deluge.instruments.modern.audio.matrix`: the modulation matrix. Its descriptors (a
  destination's space, the sources, a cable's shape), the program a layer's rules compile to, the LFOs and envelopes,
  the compiler (`compiler.cpp`, off the audio tier) and the evaluator (`evaluator.cpp`, once a block). Its own numbers
  (`:math`) are polynomials, so host and ARM compute the same values. It is a library of its own: the instrument's
  public state imports it, and the rest of this tier imports that state.

Rules:
- Import only the DSP library, the plugin types, the contract and the standard library (`scripts/layers.toml`,
  library `instruments-modern-audio`).
- Never reach `serialization`: the render tier reads the instrument's state, it never saves or loads it.
