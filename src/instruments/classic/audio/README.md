# The Deluge instrument's render tier

`deluge_instruments_classic_audio`: what a classic sound renders with, built ARM with the library flags on the device.
It is private to the instrument: the host and the UI reach it through the instrument's public modules only.

- `sources/` — the sources a unison part's two slots hold: the virtual-analog oscillators (`va/`), supersaw,
  wavetable, the DX7, the sample and the live input, the source table and slot, the Fixed backend they are written over
  (`backend.h`), and the ports through which they read the outside world (sample playback, audio input, DX7 voice).
- `engines/` — a voice's timbre generators over its unison parts: subtractive, FM, ring modulation, dual-source, the
  slot and DX7 engines, the engine table and set, and what the voice derives for an engine each block (its controls,
  block controls, source levels, pitch). `engines/drawing/` is the data the engine views draw, computed on the UI task
  and placed in SDRAM.
- `voice/` — the voice kernel, its inputs, the param view it reads, unison and its parts, the sound's config and the
  block values.
- `matrix/` — the modulation matrix: its descriptors, the compiler and the evaluator.
- `modulation/` — the envelopes and LFOs, the cable depth, the param plane and the patch routing.

Rules:
- Its words are the instrument's public modules (`deluge.instruments.classic.types`, `.state`, `.patch`) and the synth
  contracts (`deluge.synth.source`, `.engine`, `.voice`); it includes the DSP library, the base, the plugin types and
  the standard library (`scripts/layers.toml`, library `instruments-classic-audio`).
- `classic-audio-boundary` allows only three app headers, reached through `src/deluge` on the tier's private include
  path: the param runtime's numbering (`modulation/params/param.h`), the lookup tables and the allocator interface.
  `classic-audio-no-definitions` keeps `definitions_cxx.hpp` out.
