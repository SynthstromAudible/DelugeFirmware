# The modern instrument

A plugin instrument of float engine rows over a shared voice pool, by tier.

- `state.cppm` — `deluge.instruments.modern.state` (library `deluge_instruments_modern_state`): the instrument's
  state, its structure: the layers, each one's engine row and sound, key and velocity ranges, polyphony, table paths,
  matrix cables, LFO and envelope kinds and post-sum slot chain; the voice priority; and the param ids its layers
  publish beside their rows'. It picks code and memory; continuous values are params. A library of its own because
  the render tier and the glue both import it.
- `audio/` — the render tier: its matrix and voice pool (`audio/README.md`).

Rules:
- The state includes only the plugin types and `effects/slot_state.h`, and imports only the render tier's matrix and
  the standard library (`scripts/layers.toml`, library `instruments-modern`).
