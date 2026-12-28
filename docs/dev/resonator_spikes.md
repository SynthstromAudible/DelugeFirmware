# Resonator spikes on the A9

What the resonator and exciter spikes of December 2026 measured on a Deluge, what each kernel is good for, what it
leaves out, and what a per-voice resonator row could afford. It was the input to the float instrument's resonator row
(`ResonatorRow`, over `src/instruments/modern/audio/pool/resonator_stage.cppm`). Every figure comes from the DSP bench
on the rig (`tools/dsp_bench.py`, three rounds of each image, agreeing to within 0.4 cycles, sanity passed), in cycles
per sample for one voice at n = 128 unless it says otherwise; see [a9_dsp_performance.md](a9_dsp_performance.md) for the
bench, the trace and the costs of the kernels as they shipped. At 44.1 kHz the A9 has about 9,000 cycles a sample; a
float warp voice costs about 600.

The figures below are the spikes' own: standalone classes, each with a host spec and bench cases. All but one were
rewritten into the tree, over state and memory their owner holds:

| Spike kernel | In the tree as |
|---|---|
| FIR-loop string | `fp::FirString` (`dsp/fp/physical/fir_string.cppm`), the resonator row's `String` kind |
| Bowed waveguide string | `fp::BowedString` (`bowed_string.cppm`), the `Bowed` kind |
| Coupled-form modal bank | `fp::ModalVoice` (`modal_voice.cppm`), 16 modes voiced from `mode_tables.cppm`: the `Modal` kind |
| Feedback delay network | `fp::Fdn` (`fdn.cppm`), the `Body` kind |
| Exciters | `fp::exciter::{NoiseBurst, Mallet, Particles, SynthBow}` (`exciters.cppm`) |
| Sympathetic strings | the slot effect `deluge.fx.sympathetic` (`effects/kinds/sympathetic.h`), eight `fp::FirString`s |
| Lanes as time | `SampleLanes<K, N>` in `deluge.dsp.drivers` |
| Control-rate LPG | the vactrol in the float tone chain's filter/amp stage |
| Banded waveguide | not built (see its verdict below) |

## Summary

| Kernel | Cycles a sample | Today's nearest | Its cost |
|---|---:|---|---:|
| FIR-loop string, held | 24.4 | `fp::String` plain, mono | 368 |
| FIR-loop string, gliding | 42.4 | `fp::String` plain, `Poly4` per voice | 239 |
| Bowed waveguide string | 44.5 | `fp::String` dispersion, mono | 518 |
| Coupled modal bank, 16 modes | 236 | `Mono<ModalBank<16>>` | 642 |
| Coupled modal bank, 32 / 64 modes | 417 / 778 | `ModalBank<32>` / `ModalResonator` | 1,271 / 984 |
| Coupled modal bank, 64 modes gliding | 1,037 | gliding `ModalResonator` | 2,033 |
| Feedback delay network, 4 lines | 104 | — | — |
| Banded waveguide, 4 / 8 bands struck | 84.3 / 162 | — | — |
| Banded waveguide, 8 bands bowed | 243 | — | — |
| Sympathetic strings, played + 4 | 148 | — | — |
| Noise burst | 9.0 | — | — |
| Mallet | 6.9 | — | — |
| Particles (dust) | 18.4 | — | — |
| Open-loop bow | 13.5 | — | — |
| LPG, follow / strike (mono, in `FilterAmpStage`) | 108 / 111 | SVF + amp | — |

## Two placements

- **Lanes as time** (now `SampleLanes`): one voice's kernel steps four consecutive samples as one `Pack<f32, 4>`. For
  memoryless stages that is free: 2.2–2.8× on one voice's folders, drives and phase-modulated sines. A recursive loop
  can do it too when every feedback path is at least four samples long and its loop filters are FIR, so a group's four
  samples need only past samples. Strings (the period ≥ 6), the bowed waveguide (the bow ≥ 5 samples of round trip
  from the bridge) and the FDN (lines ≥ 6) qualify; a two-pole band-pass in the loop does not.
- **Control rate**: the vactrol steps once per 8 samples with its coefficients ramped across the chunk, in
  `FilterAmpStage` (one voice 207/261 → 108/111 cycles). The FIR string's glide uses the same rate.

## The kernels

### FIR-loop plucked string (`fp::FirString`)

y[n] = x[n] + Σ c_k·y[n − D0 − k]: a Catmull-Rom read at the period less one convolved with a damping FIR
[b, 1 − 2b, b]·g, six taps, the newest at least four samples old, so one voice steps four samples a step from plain
loads.

- **Cost**: 24.4 held, 42.4 gliding, 49.9 its scalar loop. Its algorithm alone is 7× cheaper than `fp::String`;
  NEON doubles that.
- **Accurate**: the fundamental within 0.04 cents at 55–880 Hz and a cent at 3 kHz; bounded at feedback 0.9999.
- **DC blocker**: the loop passes DC at full gain, so the output goes through a one-pole high-pass (pole 0.999,
  ≈ 7 Hz), in closed form fused into the loop: 5 cycles a sample. The NEON and scalar forms agree to 1e-5 (the
  blocker's rounding), the loop bit for bit.
- **Glide**: `glide_to(f)` ramps the period linearly across a render and rebuilds the taps in NEON every 8 samples
  (every 4 cost 35 cycles a sample, every 8 costs 17.5). A held note pays nothing.
- **Leaves out**: stiffness and dispersion, `fp::String`'s in-loop low-pass, a pickup position, a reduced rate (the
  lowest note is about 21.5 Hz with the 2,048-sample line), pitch above fs/6. A different, plainer sound than
  `fp::String`, not a drop-in.

### Bowed waveguide string (`fp::BowedString`)

Smith's bowed string (STK's Bowed): two round trips meet at the bow, the nut side's a Catmull-Rom read, the bridge
side's a lossy damping FIR, both at least four samples deep, so the junction and STK's friction curve (squares and one
reciprocal, no table) work on four lanes.

- **Cost**: 44.5 (124 scalar). Real stick-slip bowing for under an eighth of `fp::String`.
- **Accurate**: sustains within half a cent of pitch at 110–440 Hz; silent with the bow still; bounded across
  pressures and speeds. NEON and scalar agree bit for bit.
- **Leaves out**: the DC blocker the FIR string gained (the tree's version has its glide); the bow position is held
  at least 5 samples from the bridge; parameters held a block.

### Coupled-form modal bank (now `fp::ModalVoice`)

Each mode a rotating complex one-pole on the trapezoidal SVF band-pass's own digital pole (so it decays exactly as
`ModalBank` does), four modes to a pack, modes outer and the block inner. A glide rotates each pole by a complex step.

- **Cost**: about 12–15 cycles a mode-sample: 16 modes 236, 32 modes 417, 64 modes 778, 64 gliding 1,037 — 1.3–2.7×
  under today's banks.
- Stepping two groups of four together was 25–33 % slower (spills), so one group at a time.
- **Good for**: bells, bars, plates, membranes, bodies — any struck or excited mode set, voiced from mode tables.

### Feedback delay network (now `fp::Fdn`)

Four lines at the note's period times inharmonic ratios, each read through a Catmull-Rom tap and a lossy damping FIR,
mixed through the 4×4 Hadamard matrix as a butterfly of pack adds, lanes as time.

- **Cost**: 104 (281 scalar); most of it the four lines' 24 tap loads. Two lines or shorter reads would roughly halve it.
- **Accurate**: lossless lines keep their energy (orthogonal mix); a decay time is the rate the output falls (−30 dB at
  half of it, within 3 dB); bounded; NEON and scalar bit for bit.
- **Good for**: tubes, gongs, bowls, rooms and bodies: dense, inharmonic tails modes can't afford.

### Banded waveguide (not built)

Essl and Cook's banded waveguides (STK's BandedWG): each band a delay one period of its mode long closed through a
two-pole band-pass. Bands in lanes; the lines interleave by row, so one sample's writes are one store a pack and each
band's read is a lane load. Struck by the input, or bowed at the bands' summed velocity.

- **Cost**: 84.3 for 4 bands, 162 for 8, 243 for 8 bowed: about 21 cycles a band, against the modal bank's 12–15 a
  mode. A sample is one serial chain (the bow needs every band's sum before any band steps), so packs, not samples, are
  the parallel axis.
- **Leaves out**: integer delays (coarse tuning on high modes); the bowed onset is slow, as STK's is (STK tracks the bow
  velocity with an envelope).
- **Verdict**: worth having only for bowed bars and glass; struck, the coupled modal bank is cheaper and exact.

### Sympathetic strings (now `deluge.fx.sympathetic`)

A played FIR string driving N more through its output, one way and block-wise (a sitar's or tanpura's resonance).

- **Cost**: 148 for the played string and four: five strings at 24.4 plus about 25 for the coupling and mixing.
- **Works**: strings tuned to the played note's harmonics ring on after it decays, at more than twice the level of
  unrelated ones.

### Exciters (`fp::exciter`)

All four step four samples a step, with their state carried in registers. Noise and particles draw from one LCG four
values a step, exactly the stream one at a time.

| Exciter | Cycles a sample | What |
|---|---:|---|
| Noise burst | 9.0 | white noise times an exponential fall |
| Mallet | 6.9 | the bump 16x²(1 − x)² over W samples (peak 1, area 8W/15), no sine; free once the strike ends |
| Particles | 18.4 | an impulse of random height with probability *density* a sample |
| Open-loop bow | 13.5 | the ideal Helmholtz velocity at the bow plus friction noise while slipping; no stick-slip feedback |

The open-loop bow is a third of the exact bowed string but deaf to the resonator; it can drive any resonator, modes and
the FDN included.

## A9 lessons

- **A float compare in a NEON loop drains the pipeline.** A runtime `if (gliding)` compiled to `vcmp.f32` + `vmrs`,
  which waits for every VFP/NEON instruction in flight: about 50 cycles a group. Glide is now a template parameter;
  with that and the inlining below, the sympathetic case went from 193 to 148.
- **Helpers fall out of line.** An unrelated change pushed the ring buffer's `store()` out of line (+4 cycles a
  sample). Mark per-group helpers `[[gnu::always_inline]]` and look for stray symbols with `llvm-nm -C`.
- **Clang will not interleave independent groups**, and the NEON pipe is in order, so each group pays its whole latency
  chain. Shorten chains instead: the DC blocker as a scan cost 10 cycles a sample, as a closed form (six
  multiplies-by-lane in two accumulators, only o₋₁ carried) 5.
- **Scalar state carried between groups stalls**: the mallet's and bow's phases went scalar → NEON every group
  (40.7 → 6.9 and 27.5 → 13.5 once carried in a register).
- **Latency-bound per-group work wants a control rate**: rebuilding taps every 8 samples instead of 4 halved the glide.
- **Trace before guessing.** Two plausible explanations (scan scheduling, cache aliasing) were wrong; the PTM trace
  found the `vmrs` at once.

## What a resonator row could afford

The estimate before the row was built; the row's measured costs are in [a9_dsp_performance.md](a9_dsp_performance.md).

Example voices, one voice each, with the LPG (follow) as the amp:

| Voice | Exciter | Resonator | LPG | Total | Voices in a third of the A9 |
|---|---:|---:|---:|---:|---:|
| Plucked string | burst 9 | FIR string 24 | 108 | ≈ 141 | ≈ 21 |
| Gliding string | burst 9 | FIR string 42 | 108 | ≈ 159 | ≈ 18 |
| Bowed string | — | bowed waveguide 45 | 108 | ≈ 153 | ≈ 19 |
| Struck bar or bell, 16 modes | mallet 7 | coupled modes 236 | 108 | ≈ 351 | ≈ 8 |
| Gong or tube | mallet 7 | FDN 104 | 108 | ≈ 219 | ≈ 13 |
| Sitar-like | burst 9 | sympathetic 148 | 108 | ≈ 265 | ≈ 11 |

For comparison a warp voice is about 600. The LPG is the largest single cost in the cheap voices; an SVF + amp tone
chain instead costs a few cycles.

## Open

- **Glide as smooth modulation**: the 8-sample tap rebuild is a stepped period; vibrato depth and rate limits are
  unmeasured.
- **The FIR string's low notes**: a longer line or a reduced rate below ~21.5 Hz (the 2,048-sample line).
- **The banded waveguide**, if bowed bars or glass are wanted: its bowed onset and integer tuning first.
