# deluge_dsp

The L0 DSP library: freestanding C++23 kernels. `core/` (`deluge.dsp.core`) is the vocabulary and the kernel
framework, `vector/` (`deluge.dsp.vector`) the vector machinery over Argon, `drivers/` (`deluge.dsp.drivers`) the
loops that run kernels over blocks; `fixed/` holds the fixed-point components (oscillators, filters, delay, reverb,
DX7, pitch shift, time stretch, …) as 26 modules in the one library `deluge_dsp_fixed`: one per directory
(`deluge.dsp.fixed.<dir>`, `fixed/<dir>.cppm` with its partitions in `fixed/<dir>/`) and `sample_format`; `fp/`
holds the f32 kernels (oscillators, filters, envelopes, wavetables, physical models, the warp oscillator, …) as 14
modules in the one library `deluge_dsp_fp`, one per directory (`deluge.dsp.fp.<dir>`, `fp/<dir>.cppm` with its
partitions in `fp/<dir>/`); `fp` imports nothing of `fixed`. `docs/dev/dsp_component_architecture.md` is the shape
every component takes; `core/`, `vector/` and `drivers/` have their own READMEs.

Rules:
- Include only `base/`, `plugin/types/`, `board_config.h`, Argon (imported as the module `argon`), the SIMD and math
  system headers and the standard library (`scripts/layers.toml`).
- SIMD goes through Argon: `scripts/check_raw_neon.py` (the `raw-neon` gate) keeps NEON intrinsics, types and
  NEON-register asm out of `src/` except `dsp/vector/fixed_point.cppm`; an operation Argon lacks is added to Argon.
- Kernels run on the audio tier. Tables a component builds (the band-limited oscillators') are built once, off the
  audio tier.
- Fixed-point formats are `deluge.base.numeric.fixed_point`'s, spelled as `deluge::dsp` names (`core/fixed_point.cppm`).
