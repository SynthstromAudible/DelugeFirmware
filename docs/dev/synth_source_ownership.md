# The OO Source model — owned params + the DSP library residence (end-state design)

> Status: **design / target architecture.** Prompted by the question: *is the `SourceComponent` dispatch boundary
> the right way, when do Sources own their own parameters, and when do components migrate to the DSP library?* This doc
> defines the end-state so the `synth::Voice` lift (`synth_voice_lift.md`) doesn't bake in the legacy flat-param
> model, and so the OO/the DSP library migration has a target. It separates three concerns the earlier
> `synth_source_component_interface.md` conflated: **dispatch boundary** vs **param ownership** vs **DSP library
> residence**.

## The three concerns (kept separate)

1. **Dispatch boundary** — how the voice calls a source's render (polymorphic `SourceComponent` vs the oscType
   switch) and how app-coupled sources reach storage/`AudioEngine` (ports). *Needed for the lift.*
2. **Param ownership** — whether a source reads its modulated params from the Voice's **flat plane** by global
   index, or **owns typed params** fed to it. *The OO question; gated on the patcher.*
3. **DSP library residence** — whether the DSP primitive lives in `dsp/` owning its state + config. *The DSP library
   track.*

These are orthogonal. The lift only needs (1)-as-ports. (2) and (3) are the OO migration and should not be
retrofitted onto the lift over the legacy layout.

## Current model (what we'd be migrating from)

- **Config** is the sound's record (`instruments::classic::SoundState`) and the render's copy derived from it
  (`voicing::SoundConfig`, its `sources[s]` the oscillators' playback settings); `Source` (`processing/source.h`) keeps
  the oscillator type, the ranges' files and the DX7 patch until they become the sound's resources.
- **Modulated per-block values**: the **Patcher** reads a `ControlBlock` (patched preset values + cables) and writes
  a **flat** `paramFinalValues[]` (`ParamPlane`/`VoiceParams`, `instruments/classic/audio/modulation/param_plane.h`), indexed by the global
  `LOCAL_*` enum. Components read their slice by **A/B offset**: `paramFinalValues[LOCAL_OSC_A_PHASE_WIDTH + s]`,
  `LOCAL_CARRIER_0_FEEDBACK + s`, etc.
- The flat plane is consumed by **distinct concerns** that a typed model would separate:
  - per-source oscillator — `OSC_A/B_{VOLUME, PHASE_WIDTH, PITCH_ADJUST, WAVE_INDEX}`
  - FM — `MODULATOR_0/1_{VOLUME, FEEDBACK, PITCH_ADJUST}`, `CARRIER_0/1_FEEDBACK`
  - filter (voice-level, post-source) — `LPF/HPF_{FREQ, RESONANCE, MORPH}`
  - envelopes — `ENV_0/1_{ATTACK, DECAY, SUSTAIN, RELEASE}`
  - voice-level — `VOLUME, PAN, PITCH_ADJUST, NOISE_VOLUME, FOLD`

The patcher is **built around this flat `LOCAL_*` layout** — that's why param ownership is a patcher-era change,
not a lift change.

## End-state: typed, source-owned params

- Each **L0 DSP library component** owns its DSP state + config and consumes a **typed per-block param input** — its
  modulated values as a struct (e.g. a VA osc takes `{ pulseWidth, pitchIncrement, … }`, a wavetable adds
  `waveIndex`), *not* a flat array + `LOCAL_*` offset. The component has **no knowledge of the Deluge param enum**.
  (This is the L1-doc `BlockControls` split: oscillator-only params move to the component layer; amplitude/
  cpu-direness stay engine-level.)
- The **L1 `SourceComponent`** composes the L0 component + (for app-coupled sources) the `SampleSource`/live-input
  **ports** + the **param mapping** that produces the typed input.
- The **L2 voice kernel** composes `SourceComponent`s and owns the voice-level concerns (volume/pan/pitch, the
  filter, the envelopes) — which stay voice-level, not source-owned.
- **Modulation sources** (`sourceValues[]`: env/LFO/velocity/…) stay a voice/patcher concern; the patcher combines
  them into the typed param inputs.

## How the patcher feeds typed params (the crux)

Two stages, strangler-fig:

- **Stage A — bridge (cheap, bit-exact, no patcher change):** the patcher keeps writing the flat plane; a small
  per-component **param view** maps the flat slice → the typed struct at the source seam (exactly the
  snapshot-from-source-of-truth pattern `VoiceConfig` already uses). Components consume the typed struct. This
  proves the typed shapes + lets components stop indexing `LOCAL_*` — *behind* the interface, with the patcher
  untouched.
- **Stage B — native (the modulation rework):** the patcher writes per-component typed structs directly and the
  flat local plane is retired. Invasive (the patcher/cable engine is built on `LOCAL_*`); its own phase, gated on
  Stage A. May never be fully necessary if the bridge cost is negligible.

## The DSP library residence

The L0 primitives are the DSP library citizens — `VirtualAnalogEngine` (already `synth::`), `WavetableEngine`
(`dsp::`), the band-limited oscillators (migrated). The **typed-param-input shape is precisely what lets them be
pure L0 DSP** (no Voice / param-plane / `LOCAL_*` coupling). The DSP library track (`[[wavetable-storage-port]]`,
`[[dsp-next-fixed-layout]]`) reworks each primitive to own its bits + consume typed params; this OO model is the L1
seam that sits above them.

## Relationship to the lift (updated 2026-06-17)

Separate the **dispatch boundary** from **param ownership** (the two top concerns above):

- **Dispatch boundary — built in the lift.** The per-source renderer is unified into one `backend::Source` interface
  (the Source tier of `Phasor → Osc → Source → Engine → Voice → Instrument`): the Phase-3 `synth::SourceEngine`
  is renamed `backend::Source` and *folds in* the `SourceRenderResult` outcome, so the heterogeneous sources
  (VA / wavetable / sample / input / DX7) dispatch through one polymorphic call. App-coupled sources reach their
  **ports** (`SampleSource` + live-input + the `renderInStereo` globals) from *inside* their `backend::Source` impl.
  Ports + the polymorphic boundary are the *same* arc, not a fork. (`synth_l1_engine_architecture.md`.)
- **Param ownership — done since** (2026-12-11): each source and engine takes typed params, and none in
  `src/instruments/classic/audio/sources/` or `src/instruments/classic/audio/engines/` reads a `LOCAL_*` index; the flat plane stays the matrix's own
  (`instruments/classic/audio/modulation/param_plane.h`). What follows is the plan as written. **Param ownership — still deferred.** The
  folded `backend::Source` initially still reads its modulated values from
  the flat `paramFinalValues[LOCAL_* + s]` plane (bit-exact, unchanged). Giving each source **typed, owned params**
  is the later OO phase below — premature to retrofit during the lift (it reshapes when ownership lands).

So the lift builds the `backend::Source` *boundary* (dispatch + ports) over the *existing* flat plane; ownership is
the next phase.

## Proposed phase ordering (each bit-exact, golden-gated)

1. **Lift (L-vi ports + L-viii relocate)** — portability only; `synth::Voice` upward-ref-free over the *existing*
   flat plane. (`synth_voice_lift.md`.)
2. **OO Source phase A** — per component: define its typed param struct, bridge it from the flat plane at the seam,
   make the component consume typed (stop indexing `LOCAL_*`). Introduce the `SourceComponent` base + polymorphic
   dispatch *here* (now it carries typed params — OO-correct). Per-component slices.
3. **OO Source phase B (optional/with the modulation rework)** — patcher writes typed natively; retire the flat
   local plane.
4. **DSP library residence** — fold the now-typed-param components into `dsp/` proper (ongoing on the DSP library
   track).

This makes the **L1 engine API** real: a third-party engine receives typed params, not the Deluge's `LOCAL_*`
layout (`[[extensibility-two-boundaries]]`).

## Open questions

- The typed per-component param struct shapes (VA / wavetable / FM / sample) — derive from the `LOCAL_*` reads
  enumerated above.
- Where the param-view/mapping lives (a `synth/` adapter producing the struct from the flat span).
- Whether voice-level params (filter/envelope) also get typed structs, or stay flat (they're voice-level, not
  source-owned).
- How patch-cable de-zippering / smoothing interacts with typed structs (the patcher's per-block smoothing).
- Numerics: q31 now; the typed structs stay numeric-agnostic so the float migration is contained.

## Pointers

- The lift: `docs/dev/synth_voice_lift.md`. The (now-refined) dispatch-boundary sketch:
  `docs/dev/synth_source_component_interface.md`. L1 architecture: `docs/dev/synth_l1_engine_architecture.md`.
  Overall plan: `docs/dev/synth_untangling_plan.md`.
