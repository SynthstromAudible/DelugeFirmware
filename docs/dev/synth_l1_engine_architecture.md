# L1 engines and sources

The Deluge instrument's voice (`deluge::synth::Voice`, `src/synth/voice/`, see `synth_voice_lift.md`) keeps the
envelopes, local LFOs, modulation, porta, filters, wavefold and output stage. What it sounds like is made below it by
two tiers, in the synth library:

- **Sources** (`src/instruments/classic/audio/sources/`): one generator in one of a unison part's two slots — a virtual-analog wave, the
  wavetable, the supersaw, a sample, the live input. (The DX7 is not a slot's: it is an engine of its own.)
- **Engines** (`src/instruments/classic/audio/engines/`): one voice's timbre generator over all its unison parts. An engine family
  decides how the two slots relate.

Engines are loaded by the Deluge instrument, never by the host: what the host loads is a plugin
(`src/plugin/`). The CLAP boundary stays at the instrument (L3); this tier is a lean native C++ interface.

## The tiers

| Tier | What it is | Here | To come |
|---|---|---|---|
| L0 kernels (the DSP library) | DSP building blocks | band-limited tables, oscillators, sinc interpolator, DX7 operator graph, filters | — |
| Sources | one generator in one slot of one unison part | VA, wavetable, supersaw, sample, live input | Karplus-Strong, MI-style macro-oscillator models, granular from a sample, additive |
| Dual-source engines | the relationship between the two slots, plus noise | Subtractive (mix, A→B sync), RingMod (multiply, A→B sync) | AM, phase modulation A→B, exciter→resonator (a modal resonator, a granular slot B) |
| Whole-voice engines | one generator is the voice | FM (two modulators into two carriers, with feedback), DX7 (a DX7 voice per unison part) | an MI-style macro oscillator as the voice, physical models (a piano: exciter and strings per voice) |
| Per-sound stages | run once per sound, after its voices (the instrument tier) | the sound FX chain | a physical model's soundboard and sympathetic resonance |

Hard sync, ring-mod pairing and the FM operator graph are relationships between generators, so they live in the
engine that owns both, not in a source.

## The contracts

Both contracts are templates over a **numeric backend**, and name nothing of one: a backend supplies the sample,
level, pan and phase types, its noise stream (`B::Noise`), the records a source starts and releases a note with
(`B::SourceNote`, `B::SourceRelease`), its per-type source blocks, voice types and control structs. `Fixed`
(`src/instruments/classic/audio/backend/fixed.cppm`) is the q31 Deluge instrument's and the only one instantiated; its per-type source
blocks, note records and q31 mixing helpers are `src/instruments/classic/audio/backend/source_blocks.cppm`. The templates are named
`Basic*<B>`; the plain names (`Source`, `SourceBlock`, `Engine`, `EngineBlock`, …) are their `Fixed` instantiations,
declared in `backend.h`. Neither contract names a Deluge param index: the voice derives each engine's controls from
its param planes.

### Source (`deluge.synth.source`, `src/synth/source.cppm`)

`BasicSource<B>`: stateful (phase, feedback, playback position live in the source).

| Member | Does |
|---|---|
| `note_on(const B::SourceNote&) → bool` | starts the source for a note (a sample's reader, a DX7's pooled voice, the input's channel); false when it cannot play |
| `render(const BasicSourceBlock<B>&) → SourceRenderResult` | adds one block into the buffer: `Active`, `Unassign` (it ended), or `Skip` (this part sits out the block) |
| `release(const B::SourceRelease&) → bool` | the note-off (a sample plays past its loop end; a DX7's key-up); false when it ends now |
| `unassign(bool)` | lets go of what it holds |
| `current_phase()`, `advance_phase(delta)` | an oscillator's phase, which osc sync reads from the master and advances on a skipped master |
| `takes_input()` | declared: a processor source that renders the other slot's audio (a resonator); false everywhere |

`BasicSourceBlock<B>` holds the common inputs (buffer, stereo layout and pan, the amplitude ramp, the pitch, an
optional `SyncMaster`, scratch, the noise stream) and a small block per source type (wavetable bands and morph, DX7
patch state, a sample's porta and cache inputs, the live input's interpolation size).

### Source slots (`src/instruments/classic/audio/sources/slot.cppm`)

A unison part (`UnisonPart`, `src/instruments/classic/audio/voicing/unison_part.cppm`) has two `SourceSlot`s. The kinds of source a slot plays
are the rows of one table (`src/instruments/classic/audio/sources/table.cppm`): each row names its source class, the `OscType`s it
plays, whether the slot holds it per note or keeps it bound to a port, and its hooks (bind, note-on, build, release).
The slot's variant and its ported members are generated from the rows, and its note-on, lookup, binding and release
walk them. A slot holds:

- the note's **oscillator source** in place, in a `std::variant` of the held rows' sources (VA, wavetable, supersaw),
  built at note-on and kept across notes while its class is unchanged, so a free-running oscillator keeps its phase;
  a VA wave change on a re-triggered voice keeps the built wave;
- the **port-backed sources** (the ported rows: sample, input), bound to the firmware's ports for the voice's life;
- the phase state every mode shares (`SlotPhase`: `osc_pos`, the stored increment, FM's carrier feedback, `active`).

`source_for(type)` is the source that renders a slot's current type: the port-backed one by type, else the held
oscillator, whatever its class; null when the slot holds none (a mode change under a live voice can leave it so), which renders nothing.

### Engine (`deluge.synth.engine`, `src/synth/engine.cppm`)

`BasicEngine<B>`:

| Member | Does |
|---|---|
| `note_on(const BasicEngineNote<B>&) → bool` | starts the note over the parts the voice lends; false when it cannot play |
| `calculate_phase_increments(note)` | each part's increments, at note-on and on a note change |
| `randomize_part(u, noise)` | a new voice's random phases beyond its sources' (drawn after theirs) |
| `render(const BasicEngineBlock<B>&) → EngineRenderResult` | adds one block into the voice's buffer; reports a stereo buffer and whether every part's sources ended |
| `release(parts, info, rating)` | the note-off's source releases |
| `owns_envelope()` | declared: the engine shapes the amplitude itself (a physical model's decay); false everywhere, not read yet |
| `sound_stage()` | declared: a `BasicSoundStage<B>` the instrument would run once per sound after its voices; null everywhere |

`BasicEngineNote<B>` carries the sound's config (`voicing::SoundConfig`, `src/instruments/classic/audio/voicing/sound_config.cppm`: its voicing
and unison layout, its engine settings and its LFOs, which the Deluge instrument derives from its state in one place,
`DelugeSynth::derive`) beside the note's own values.
Each block, the voice and its engine read that config beside `backend::BlockValues` (`src/instruments/classic/audio/backend/block_values.cppm`):
the host's facts, the transport's synced LFO rates, what the sound's params make of this block (read through
`synth::param_view`), its expression, and the slot settings the runtime still holds.

`BasicEngineBlock<B>` carries the voice's buffer and scratch, the unison parts and the shared `SourceLevels` it lends,
the voice config and per-voice block, the noise stream, and one control struct per family (`DualSourceControls`,
`FmControls`, `engine_controls.h`), of which the voice fills its family's.

## Component states

Beside each contract sits the state its component saves: plain value types the instrument's record
(`instruments::classic::SoundState`) composes, so what a file writes is exactly what the components hold.

The states are the instrument's public module `deluge.instruments.classic.state` (`src/instruments/classic/state/`):

- `:source`: `Tuning`, `Pitch` (a tuning and an optional retrigger phase), and one state per
  source kind (`VaState`, `WavetableState`, `SampleState`, `InputState`) in the `SlotState` variant, and `Dx7State` (the
  DX7 engine's pitch and patch).
- `:engine`: `DualSourceState` (two slots and their sync), `SubtractiveState`,
  `RingModState`, `FmState` (carriers, sync, modulators), and `Dx7State`, in the `EngineState` variant.
- `:lfo`: `LfoState`, an LFO's shape and sync, read from the record to the render.
- `:voicing`: `VoicingState` and `UnisonState`; `:envelope`: `EnvelopeState`, an envelope's mode, curve and follow.

What a switch of engine or kind leaves behind is the instrument's `Recall`, not a component's; the derived render
settings are `voicing::SoundConfig` (`DelugeSynth::derive`).

## The engines

- **`SlotEngine`** (`engines/slot.cppm`, the engines module's `:slot`): the per-source note-on every engine here
  shares — each source marked active in every part where it can sound (`mark_active`), its phase increments worked
  out, its slot started (`start_sources`) — over the Deluge voice's slots. A wave's increment is UQ0.32 cycles per
  sample, a sample's or live input's is UQ8.24 of its own rate (`own_rate_increment`); both go through one
  `unison_increments`, and the own rate crosses into the slot's shared word once. `retire_parts(parts, from)` lets
  the parts above a unison count go.
- **`DualSourceEngine`** (`engines/dual_source.cppm`): the per-source loop through the `Source` contract, the A→B osc-sync
  capture, the noise source, the level pre-roll helpers and the sample/DX7 releases.
  - **`SubtractiveEngine`**: the mono sources, then the stereo ones over a stereo copy, source 1 optionally synced to
    source 0, plus noise; the voice filters afterwards.
- **`FMEngine`** (`engines/fm.cppm`): a whole-voice engine. It ignores the slots' sources: its carriers render over each
  slot's `osc_pos` and carrier feedback, and its modulator grid (phases, increments, feedback, level de-zipper) is its
  own. It seeds and randomizes the modulators and works out their increments.
- **`Dx7Engine`** (`engines/dx7.cppm`, `:dx7`): DX7 mode, a whole-voice engine of its own over no slot. Each unison
  part's DX7 voice, active flag and increment are the engine's. A part that stops playing (too high, a DX7 that cannot
  sound, or above the unison count), at a note-on or a pitch change, is retired: its pooled DX7 voice goes back. It
  renders the parts at the DX7's level (ramped across the block as the oscillators' levels are, held on a filter-gain
  change or a slow first attack) and pans them across the unison spread. Its note-on reads `Dx7Setup` (the patch, the
  DX7's pitch, whether it can sound) and marks the voice's slots inactive; its render reads `Dx7Controls` and the
  block's `dx7_active_currently` / `dx7_patch_changed`. It has no noise source. The voice fills its controls from the
  DX7's own params: its level, amplitude modulation and pitch adjust (`dx7Level`, `dx7AmpMod`, `dx7PitchAdjust`).

The engines are rows of `engine_table.cppm` (each names its saved state, its mode and whether its state holds the two
oscillator slots); the saved `EngineState` variant is generated from them. Which engine plays a row is the engines
module's `EngineOf<Row>` in `engines/engine_set.cppm`, so the table names no engine.

Each engine owns the params it reads (`instruments/classic/engine_params.h`, one list per row): the oscillator
engines the slots' volume, pitch adjust, pulse width and wavetable position, the noise, FM's carrier feedback and its
modulators; the DX7 its level, amplitude modulation and pitch adjust. Every other param is the sound's (the voice
chain, the envelopes, the LFOs, the effects, the wave fold, which folds any engine's output). `param_is_live(mode, id)`
answers which are reachable and saved: only the playing engine's and the sound's. Cables, knobs, MIDI learn, the menus
and automation refuse a parked engine's params, the render skips its cables, and a save writes none of them; a mode
change keeps their values and cables in memory, so they come back when the engine plays again. Subtractive, ring
modulation and FM share one list, so they are not exclusive of each other: splitting them changes every sound's file,
which comes with save-format B's engine record. The voice holds **one of each** in
an `EngineSet` (`engines/engine_set.cppm`), whose `for_mode()` picks the mode's row. A sound's mode
can change under a sounding voice (undo, a preset applied, a load — only a settings Edit's `bridge::applyChange` stops
the voices for a new engine), so every engine keeps its state while another plays, and the unison parts and
the source levels (`SourceLevels`, the de-zipper FM and the dual engines share) stay the voice's, lent per call.

## What stays in the voice

Envelopes, local LFOs, the voice's matrix pass and param planes, MPE smoothing, porta, the pitch adjust, the play-once sample's
auto-release, the overall amplitude (with FM's unison compensation, which FM works into its carriers), the filter set,
wavefold, saturation, pan and the output stage, the cull stamp and rating, and the decision to unassign or fast-release
when every part's sources ended. It derives each engine's controls from its param planes
(`Voice::dual_source_controls`, `Voice::fm_controls`), including the sample-cache test over the pitch cables.

## Adding to it

- **A source** (Karplus-Strong, an MI-style macro-oscillator model): a class deriving `Source` and a row in `source_table.h` (a held row
  with its `build`, or a ported row with its port's hooks). The slot, the voice and the engines are unchanged.
- **An engine**: a class deriving `Engine` (or `SlotEngine` to reuse the slot lifecycle), a row in `engine_table.cppm`,
  its `EngineOf` in `engines/engine_set.cppm` and its word in the instrument's `words.h`, with its control struct if it needs one; `tests/unit/dsp/synth_engine_spec.cpp` drives an engine
  and a source written against the contracts alone.
- **The declared hooks** come into use with the engines that need them: `takes_input` with exciter→resonator,
  `owns_envelope` and `sound_stage` with a physical model.

## The float instrument plugin

The float instrument (`src/instruments/modern`, `modern::instrument::Instrument<H, Rows...>`) is built from float engine
rows, each a **whole voice chain**: a pool chain type (a tuple of stages), its `Sound` (the choices that pick code,
which become the pool's `Shared`), the values a part takes at its start (its settings: the envelope's program, from the
envelope's params), its own params numbered from 0, the per-part block controls it writes each block, and the bank costs
it books (`audio/rows/contract.cppm`, concept `engine_row`). The warp engine is the first row (`audio/rows/warp.cppm`);
Wavetable FM is the second (`audio/rows/wfm.cppm`: six wavetable or sine operators, each heard at its output level and
sending at its mod amount through a phase-and-position grid, `src/instruments/modern/audio/pool/wfm_voice.cppm`); the
resonator engine is the third (`audio/rows/resonator.cppm`: an exciter into a per-voice resonator, below; its kernels'
spike measurements are in [resonator_spikes.md](resonator_spikes.md)). A layer's table paths are up to six, one per
operator that reads a table, and the row params a host addresses are layer 1's row's. A Deluge-style voice is a
generator stage before the shared SVF and amplifier; a drum or modal engine owns its whole chain. A delay-line kernel
may be a pool stage when its line belongs to the part's **slot**, not its lane (below, "Per-voice lines"); a layer-wide
resonator is still a slot after the voices are summed.

**Layers and pools.** The instrument's state is structure: up to four layers, each a row's sound, key and velocity
ranges, polyphony and table paths. Continuous values are params (a layer's row params are the row's ids plus
`layer << 16`; its level and pan are `0x100` and `0x101` plus the same). Each layer plays in its own pool, sized by its
polyphony and allocated through the host. A **generation** is a state with what it holds (its pools and its table
leases): `set_state` builds the next one on the interaction tier, keeping a layer's pool where its row and polyphony are
unchanged; the audio tier takes it at a block edge, renders the generation it replaced once more with its voices faded,
and retires it; the interaction tier frees a retired generation at its next call.

**Tables.** A layer leases a table for each oscillator whose shape reads one: its row says the kind (`table_kind`: a
flat read, `FloatWavetable`, or warp's rotating `WAVETABLE_2D`, `FloatWavetable2D`) and the render rate it reads at
(`table_rate`, 1 or 2). A path is a file (relative to the host's root) or a built-in, `builtin:harmonic-scan`,
`builtin:vowels`, `builtin:sine-saw` or `builtin:drawbars`, generated from spectra by the table builder
(`dsp/fp/wavetable/builtin.cppm`); its request carries its read rate (`builtin:vowels@88200`, the sample rate times the
render rate), since Vowels' formants sit at fixed frequencies and it builds each band for that band's pitch. A new layer
names its row's built-ins (`default_tables`: warp both oscillators Sine → Saw; Wavetable FM's six operators Sine → Saw,
Harmonic scan, Vowels, Drawbars, Sine → Saw, Harmonic scan); a saved layer reads back the paths it saved. The leases
are served by the host's `deluge.resources`, or, when the host has none (a desktop DAW), by the shared provider
(`plugin/resources`, library `deluge_resources`) that the desktop plugin registers as `ClapHost`'s fallback: one
entry per (kind, path), reference-counted, built once off the audio tier through the host's job runner (the plugin's
worker thread), its file read and its memory taken through host seams (the disk's WAV files, the heap), and its view
published by a release store that the audio tier reads with an acquire load; a built built-in stays after its last
lease (a reactivation finds it ready), a file goes with its. A table is silent until its build is
done; a build that fails publishes nothing.

**The boundary.** Inside an instrument everything is C++ and statically dispatched (`plugin/instrument.h`, concept
`instrument`: CLAP's lifecycle, events, note ids and ports). Between the host and any instrument is **CLAP's ABI**: one
adapter, `plugin/clap/make_plugin.h`, turns an instrument into a `clap_plugin_t`, and the host holds every instrument as a
`plugin::clap::Hosted`. The Deluge's own needs are CLAP extensions (`plugin/clap/ext/`): `deluge.budget` (marginal cost,
cull rating, cull, voice count) and `deluge.budget-host` (admit, CPU pressure, the voice clock); `deluge.memory`
(allocation with a fast or large placement); `deluge.resources` (leases on files such as wavetables); and
`deluge.state-tree` (the state as the song file's tree). The voice cull walks budget participants: the legacy sounds as
one, each hosted instrument as another (`processing/engines/cull_participants.h`). The same instrument builds as a
desktop `.clap` (`tools/clap`), which clap-validator checks.

**The mod matrix** (`instruments/modern/audio/matrix`, wired in the render tier's layers and the codec): each layer
routes sources onto any of its params by up to 16 cables, held in its state; their depths are params (16 depth slots,
−1 to 1, a fraction of the destination's span). One rule: a param declares its mod space (`LINEAR` plain units, `LOG`
octaves, `LEVEL` a level's square root, `SCALE` a factor) and scope (per part, or one for the layer); a cable adds
depth × span × its shaped source (polarity, invert, a power curve) in that space, then the value is clamped; on a
`SCALE` param (the layer's level, the parts' gain) each cable multiplies instead, by 1 + depth·(s − 1) (1 + depth·s
for a bipolar reading), so two cables on a loudness never cancel; a depth cable adds to another cable's depth, one
level; an uncabled param is its value exactly. The host's `ParamMod` adds to a param's value
as a knob moved. Sources: the note's own (velocity, note, MPE X/Y/Z, a random value fixed for the part, its place in
its unison), four macros, four LFOs, each its own kind (per layer or per part, free or restarted by a note, at its
rate or a tempo division locked to the host's beat, seven computed shapes including the warbler), and four envelopes
(ADSR, AD, AHD or ASR, their curves, per part, opened by its note, or per layer, by its first held note, legato or
not), whose times and levels are layer params like any other. `dsp::fp::EnvBank` steps an envelope's `Program` a
block at a time in closed form, sharing its curve and its stage rules (`stages.cppm`) with the per-sample `fp::Envelope`.
**Lanes are parts.** A part's modulation state (`PartModT<V>`: its LFOs and envelopes, its mix, its envelopes' params,
its amp program's bookkeeping) is the voice pool's per-lane state, packed in the part's bank beside its stages' states
and moved with it; a layer's four LFOs and four envelopes are each one bank, a lane each. A layer pass each block
evaluates the layer destinations (the LFO rates, later F3's slots) and the layer's LFOs and envelopes; a part pass,
as the pool asks for a bank's controls, runs over the bank's lanes (four parts per NEON operation: `evaluate_lanes`,
LFO k and envelope k of the bank's parts as one bank), then hands the row its values as V by param id and the lanes'
notes, and the row builds the bank's block controls in one call (`R::controls<V>`: the warp oscillators' blocks and the
SVF's gains over the lanes, each lane's pitch exactly by `std::exp2`); the mix gains, read a bank at a time, glide
across the block. The compiler (interaction tier) refuses routings it cannot make, and the
codec refuses them, as `set_state` does before it changes anything. A new layer's two cables are velocity (squared by
its curve) and ENV 1 onto its parts' gain, so a part sounds at level · velocity² · ENV 1. Loudness is an ordinary
target: the plain ENV 1 cable (a per-note ENV 1, unipolar, not inverted, uncurved, at depth 1) is applied by the pool's
amp stage sample by sample, so attacks do not depend on the host's block; each part rebuilds its amp
program from its own modulated ENV 1 params when they change (`PartSettings` in the pool's controls), so a knob, an
LFO or velocity reach a held note; a part moves between ENV 1's program, a hold and a gate from the stage it is in. A
shaped ENV 1 cable or one below depth 1, or another envelope on the gain, is applied per block like any cable; the instrument then ends a part when those envelopes rest, and with none on the gain a part ends a block
after its note-off. The layer LFOs and envelopes live with the layer's pool, so a new state that keeps the pool keeps
them running; one restarts when its kind changes. A part LFO that runs free starts at its phase plus one drawn for the
part.

**The slot chain** (`src/effects/slot_chain.{h,cpp}`, `src/effects/kinds/`). A layer's post-sum chain holds up to eight
effects by stable slot id (`effects::ChainState` in the layer's state: each slot's id, its kind's CLAP id and the
effect's own state, which may nest a rack's chains). Each kind is a C++ effect (`plugin/effect.h`, concept `effect`:
CLAP's plugin without notes, a stereo block processed in place, a dry/wet param of the same id in every kind that mixes
(the sympathetic strings add to the dry signal and have none), each param gliding across a block (the sympathetic
strings glide their pitches and level and take coupling, decay and brightness per block)) made a `clap_plugin_t` by the
same adapter as the instrument, with an in-place audio port pair and CLAP's tail extension; the kinds are a compile-time
list made a runtime table (`kinds.h`: `deluge.fx.svf`, `.ladder`, `.string`, `.modal`, `.sympathetic`), and they build
as a desktop `deluge-fx.clap`. **The sympathetic strings** (`kinds/sympathetic.h`) are a sitar's tarabs or a tanpura
shared by the layer: eight undamped `fp::FirString`s excited by the layer's mono sum times a coupling (at most 0.1),
tuned to a root plus a tuning's intervals (Octaves, the four doubled 5 cents sharp; Fifths; Major; Minor; Scale), each
fundamental falling 60 dB in the decay at any pitch and brightness (its loop gain makes up what the damping takes from
it each pass); even strings left and odd right, times the level, through the soft clip (a held note at a 30 s decay
blooms toward 2000×; the clip keeps it under 2), added to the dry signal. A root or tuning change glides the strings
over a block; the lines (64 KB) are Large, once per layer. A drone that follows the bass: pitch 0 and `LowestHeldNote`
cabled into it at depth 1. `SlotChain::build` (interaction tier) keeps every slot whose id and kind match from the chain
it replaces, its instance, memory and state handed on as a kept pool is; a new slot is created, given its state and
activated, and a slot that cannot be is a refused build, nothing changed; a kind the list does not know is an empty slot
whose state is kept and written back. The instrument is its effects' host (`plugin/clap/effect_host.h`): their memory
comes from its host with their placement. A layer with slots renders its parts (level and pan applied per part) into a
layer buffer, runs the chain over it and adds it to the output; a layer without renders straight into the output, as
before, bit for bit. On the block a new generation takes over, a changed chain crossfades from the old chain's output
over one block (a slot the new chain kept runs once, in it). Slot params are the layer's params at `0x200 + 32·slot id +
index` (a kind's params by position, dry/wet at 31), stable across reorders; a layer pass evaluates the cables onto them
as a second program (layer scope only), with two layer sources for resonators, `LastNote` and `LowestHeldNote`
(semitones / 127, so a depth-1 cable onto a 0–127 pitch gives the note exactly), and hands each slot its changed values
as `ParamValue` events. A kind change resets that slot's params to the new kind's defaults, drops the cables onto it,
and changes the param list: on a CLAP host the instrument asks for a restart and rescans (`params()` is the instance's).
A slot still ringing after the last voice keeps the instrument at `plugin::Status::Tail`. **Buses and sends are the
song's**, not the instrument's: a return is a track with a chain and no instrument, a send a level on a track's channel
(P5, reusing `SlotChain`); this supersedes the reverb send as an instrument's second output port.

What follows: the drum resonators and the legacy effects as slot kinds (F3a-2) and the per-voice chain (F3b); the
drum engine and note groups (F4); the
float instrument in a song, which needs P5-4's param state and P5-5's device kinds (F5); and the legacy instrument
behind the same boundary, after P5-4 and ModelStack stage 2 (F6). See `TODO.md`.

**The voice pool** (`audio::pool::VoicePool`, `src/instruments/modern/audio/pool/`) holds a float sound's voice parts,
one mono lane each (a voice × unison part), in banks shaped from the live part count: a Poly4 bank for every four parts
and one bank for the rest (1 → Mono, 2 → Poly2, 3 → Poly4 with a lane parked). A chain is a tuple of stages, each
declaring the contract in `audio/pool/stage.cppm`: a sound-level `Shared` holding code-path choices only (modes, shapes,
the rate, table views), compared with `==`; optional `SettingsT`, the sound's values a part takes at its start
(`set_settings`: an edit reaches the next notes only); per-lane `CoefficientsT` (built at note on), `BlockT` (written by
the pool every block, the only per-block configure) and `StateT`, all declaring `fields`; a whole-block `render_block`;
and the optional release and finished hooks. Its owner may keep a state of its own per part (`PartStateT<V>`, with
`fields`), which the pool packs in each bank and moves with the part; controls and gains may be asked a bank at a time.
A stage may also step one sample at a time (`steppable_stage`: begin, run_length, prepare_run and a stepper whose mode
is fixed per block), as `dsp::Chain` steps its parts. A bank is the pool's own struct of every stage's parts over one V:
its leading block-only stages render a whole block each, then its steppable stages run fused, each sample through every
stage, each stage keeping its own runs, so the result is the stage-by-stage render's bit for bit. `render_into` adds
each bank's lanes, times their gains, into a stereo mix inside that loop (lanes in order, banks in order), so a fused
bank never stores its block; the float instrument mixes this way. **Note events land on their sample.** A part noted on
at sample k of a block is live but unplaced: after the banks render it runs ahead alone in a scratch Mono bank over
samples k..n, and layout places its lane at the next edge, so lanes still move only at edges and nothing renders twice.
A release takes the sample through the stage hook (`release(…, at)`): the envelope's scheduled gate (`gate_off_at`) ends
a run there, so the step pays nothing and the fused render stays exact. **Fades are the pool's.** A steal, cull or choke
ramps the part's lane linearly to 0 over the pool's fade length (the host's block) from its sample: each lane carries a
gain ramp, applied as a bank's block leaves it, only in a bank with a lane ramping, so a chain with no amplifier fades
too; the part retires at the edge after its ramp ends. A pool holds its polyphony and four parts more (`kFadeSlots`): a
note steals while the parts that will sound exceed the polyphony, and the stolen part fades in a slot of its own, so the
stealing note starts on its sample. **An edit to `Shared` crosses held notes over in one block.** `set_shared` takes
effect at the next edge; an edit that changes it marks each part that sounded and is not leaving, and each bank holding
one renders twice: a copy, with last block's controls, under the old `Shared`, its crossing lanes falling 1 → 0 over the
block, then the bank itself with those lanes' changed stages started afresh for their notes, rising 0 → 1 (stages whose
`Shared` is equal carry on). Parts admitted at that edge start under the new `Shared`; a part still to run ahead has its
changed stages started afresh under it; leaving parts switch in place. `Change::InPlace` switches every part in place,
for a change the budget would make (none is wired yet: the warp row's dire rate is not set by the instrument). A new
state that changes only a layer's sound keeps its pool and crosses its notes over; one whose new table is not ready yet
crosses to silence and back when it is. A pool refuses a note (`note_on` returns 0) only when the voices it has dropped
before they started, with those that still may be, would outnumber what it can name at the next edge. The float
instrument passes each event's offset. Lanes move between banks (`get_lane` → `set_lane`, exact copies) only at block
edges and only when the shapes change, so a part's output never depends on where it sits: `voice_pool_spec` holds every
pooled part to its solo Mono render bit for bit, across growth, unison spread, release, steals, culls, fades and
crossfades. A steal or cull takes whole voices (released voices first, then the oldest). The pool's cost is per bank,
from the chain's measured cycles per bank width (`CostTable`), with the marginal cost and saving of a change in parts
for the host's voice budget.

**The BLEP voice** (`src/instruments/modern/audio/pool/blep_voice.cppm`) is the float voice slice's voice as three pool
stages: the oscillator's and the SVF's own coefficients are their per-block `BlockT`, the envelope's program is the
sound's settings and each part keeps the one it started with, and the amplifier is `(x · e) · gain`, as `fp::Vca`
computes it. A part alone equals the slice's `Mono` chain bit for bit. In a bank its envelope runs at the bank's split
(the least run of its lanes), so a pooled part stays within 2^-18 of its solo render (`voice_pool_chain_spec`); without
the envelope it is exact in any packing. Its bank costs on the A9 are `kBlepVoiceCosts`; the figures are in
`docs/dev/a9_dsp_performance.md` ("Float voice pool").

**Per-voice lines.** A pool stage may keep a line per part (`has_lines`,
`src/instruments/modern/audio/pool/stage.cppm`): its `render_block` takes the pool's `Lines`, one region per slot
(`polyphony + kFadeSlots` of them), each a cache line past the line's bytes, rounded, so consecutive slots sit in
different cache sets. A part keeps its slot for its life, so its line survives every lane move with no copy; the pool
sets `NoteOn::slot` when the part takes its slot, and a line stage keeps the slot plus one in its state, so a parked
lane (value-initialised) touches no line. A line stage renders whole blocks, before any fused tail, and keeps nothing in
`Shared`: the crossfade's copy and the bank then step it alike over the same line (asserted). An engine declares its
bytes per slot (`line_bytes(sound)`); the generation allocates the pool's lines with `plugin::Placement::Render`,
on-chip SRAM only (memory class R in the memory layout design), and when there is no room takes the whole pool's lines
from SDRAM and counts the spill (`Instrument::lines_spilled`), never moving them while the pool lives. The host's block
pools (`MemoryService::pool`) are the shared form of the same rule, on-chip chunks first and SDRAM counted after; the
lines stay the generation's own because one pool's lines are one allocation. A pool is kept across states only while its
engine, polyphony and bytes per slot are unchanged. A line nobody cleared is never heard: the kernel reads anything
older than what it has written since its start as silence. The FIR string prefetches its lines into L1, so a spilled
pool costs about 6 % more at 16 voices (11.8 % without; the L2's settings don't help): `docs/dev/a9_dsp_performance.md`,
"Per-voice lines".

**The resonator voice** (`src/instruments/modern/audio/pool/resonator_stage.cppm`, `resonator_voice.cppm`) is the
resonator engine's source: an exciter (Noise, Mallet or Grains, `dsp/fp/physical/exciters.cppm`) into a resonator
(String, the FIR string, `dsp/fp/physical/fir_string.cppm`; more kinds to come), each live lane's part rendered alone,
lanes as time, over its slot's line, a Poly bank's columns reaching its vectors through a transpose; then the shaper and
the filter/amp. The exciter and resonator kinds are the sound's settings, taken at a part's start (`settings_for` takes
the sound), so an edit reaches the next note and a ringing one carries on; a kind needing a different line size builds a
new pool, whose swap fades the held notes. The string glides to each block's pitch; once released its loop gain falls by
the release damping, and the part finishes when its output has stayed under −100 dBFS for four blocks after its release.
The noise seeds from the note, not the slot, so a pooled part is its solo render bit for bit.

**The Modal resonator** (`dsp/fp/physical/modal_voice.cppm`, `mode_tables.cppm`; design in
`docs/superpowers/specs/2026-12-07-modal-resonator-design.md`) is the second resonator kind: 16 modes a voice, each a
rotating complex one-pole on the trapezoidal SVF band-pass's pole, four to a vector, their state (complex state,
ramped gain, pole and last pole for the glide) in the voice's slot line in place of String's delay, zeroed at a
part's start. The voicing reads the macros every block: structure is the shape across six mode tables (string, bar,
marimba, membrane, plate, bell, at structure k/5, the default 0.4 marimba), their log ratios interpolated between;
character the material (each mode's T60 shortened up the modes); position the strike point; brightness the tilt;
decay the reference mode's T60 (shortened up to 10× once released). A measured per-shape level holds a strike's
loudness within about 1 dB across structure. Modal's line is much smaller than String's, so a switch between them
builds a new pool and the ringing notes fade at the swap.

**The Bowed resonator** (`dsp/fp/physical/bowed_string.cppm`; design in
`docs/superpowers/specs/2026-12-08-bowed-resonator-design.md`) is the third kind: Smith's bowed waveguide (as STK's
Bowed), a nut line and a bridge line of 1024 samples each in the voice's slot line (so the lowest note is about
43 Hz), meeting at the bow's friction junction, which steps four samples at a time. Its bow is the **Bow** exciter:
the bow's speed (exciter level × velocity) rises over an attack (the exciter shape, 5 ms to 1.5 s) while the note is
held, and its contact falls to nothing over 20 ms once released, so the string rings out; character is the bow's
pressure, position the bow point, decay the bridge loss. Into String or Modal the Bow plays as Noise; a strike into
Bowed drives the string with the bow off it. String and Bowed take the same line size, so a switch between them keeps
the pool and the ringing notes ring on.

**The Body resonator** (`dsp/fp/physical/fdn.cppm`; design in
`docs/superpowers/specs/2026-12-08-body-resonator-design.md`) is the fourth kind: a pitched four-line feedback delay
network, a box, a tank or a plate ringing. Its lines (1024 samples each, 16 KB a voice in the slot line) sit at the
note's period times ratios 2^(structure·k): every line the period at structure 0, an inharmonic 1 : 1.29 : 1.59 :
1.91 at 1, the period clamped so the longest fits (the lowest note about 83 Hz at structure 1, 43 Hz at 0). The mix's
two butterfly stages rotate by character·π/4 (four combs at 0, fully diffuse at 1, orthogonal at every angle), and
position sets where the strike enters and the ring is heard; the macros stay live, glided and ramped per block. Its
lines are a size of their own, so a switch to or from Body fades the ringing notes.

**The resonator's params are macros** (`docs/superpowers/specs/2026-12-07-resonator-macros-design.md`): one set every
resonator kind reads its own way, as Mutable Instruments' Rings does, so a param's id, saved value and cables mean the
same control whatever the kind. They are exciter level and shape, decay (seconds to fall 60 dB, whatever the pitch:
each part's loop gain is 10^(−3·P / decay) from its own period), brightness, position, structure, character and
release damping, then the tone six. The String reads position as a pickup: its output combs the line with its sample
position·period back, the level held, position 0 the plain string. Structure and character wait for the kinds that
read them (Modal's shape and material, Bowed's bow pressure). **The kinds are settings**: `exciter` and `resonator`,
row params flagged `Stepped | Enum | Setting` with named steps (`FloatParam::choices`). A host steps them by name and
never automates them; a value for one doesn't land in the layer's values but goes to the interaction tier
(`request_main`), where the instrument writes it into the newest state through the row's `set_setting` and
`set_state`. So a kind edit reaches the next notes, and one that changes the line size gets its new pool there.

**The warp voice** (`src/instruments/modern/audio/pool/warp_voice.cppm`) is the warp engine's voice source as a stage
before the same SVF and amplifier. Per chunk of 32 output samples it renders the dry oscillators the routing reads first
(the other oscillator is always read dry, its dry phasor a hard sync's master), then the noise and each slot's ratio
sine, then each oscillator with its slots (self is FM phase feedback), mixes them at 2× and decimates once per part;
with no slot on, or under CPU pressure, it renders at 1× (the warps kept). Each slot's dry/wet blends in its domain: a
read warp's phase displacement, an output warp's samples, the phasor warps against a dry phasor's read. Its scratch is
one static buffer shared by the lane types. Without the envelope a pooled part is its solo bit for bit; its bank costs
are `kWarpVoiceCosts` ("Float warp voice through the pool").

## Tests

- **Golden masters** (`golden-synth`, `golden-synth-arm`): byte-identical on x86 and ARM. The
  `voice/` and `stereo/` cases pin the engines' own paths: ring-mod sync (mono and spread), osc sync to a silent master,
  noise without a filter and across a spread unison, a DX7 that was in osc 2 (its osc B level moved to the DX7's), a retriggered supersaw, a mono voice's osc 1
  turned saw → square (keeps its saw) and saw → supersaw (builds one) between notes (`RENDER_SETTING`), and FM
  re-triggered on a mono sound.
- **`tests/unit/dsp/synth_engine_spec.cpp`**: an engine and a source the voice does not know, started over the voice's slots
  and rendered; each family through a voice (subtractive mixing and syncing, ring-mod multiplying, FM modulating); a
  voice whose sound changes mode while it sounds. `tests/unit/dsp/synth_voice_spec.cpp` plays the voice's lifecycle.
