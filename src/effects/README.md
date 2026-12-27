# deluge_effects

The built-in effects, for the instruments' FX sections and the host's chains: delay, reverb, compressor, mod FX, granular, bitcrush, equalizer and filters; the sound FX section and the
master chain; the slot chain and its kinds (`kinds/`: ladder, SVF, modal, string, sympathetic), each hosted across
CLAP's ABI; and the effects' params, setting rows and codec.

Rules:
- Include only `plugin/`, `serialization/`, `dsp/`, `base/panic.h`, `base/sample_rate.h`, `base/numeric/` (the
  fixed-point types), the CLAP headers it hosts its slot kinds through, and the standard library
  (`scripts/layers.toml`). It names no instrument, `synth/`, model or host type.
- An effect follows `plugin/effect.h`: activate, deactivate and set_state run on the interaction tier and may
  allocate through the host; process runs on the audio tier and never allocates. A param changed between blocks
  glides across the next block.
- It reaches no allocator, heap or app loop itself: an owner hands its chain the host's memory service
  (`plugin/memory_service.h`), from which the mod FX, granular and stutter allocate their rings and the delay reserves
  and takes its tapes.
- Adding a slot kind is one entry in `kinds/kinds.h` and one case in `kinds/kinds.cpp`.
