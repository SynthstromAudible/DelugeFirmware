# DSP performance on the Deluge's Cortex-A9

What the RZ/A1L's Cortex-A9 r3p0 and its NEON MPE charge for the kind of code the DSP library runs, and what follows for how
kernels are written. Every number here was measured on a Deluge with the tools in [Measuring](#measuring). The A9
references are in the ARM manuals: the Cortex-A9 TRM (DDI 0388I) and the Cortex-A9 NEON MPE TRM (DDI 0409I).

## Measuring

- **The bench** (`DELUGE_DSP_BENCH`, `tools/dsp_bench.py`): it times components with the A9 PMU at boot, one RTT line per
  case and block size. It reports cycles per sample, plus L1 refills, renamed instructions, data-cache stalls,
  issue-empty cycles and NEON instructions. See the "Measuring" section of
  [dsp_component_architecture.md](dsp_component_architecture.md).
- **The PTM trace** (`tools/deluge_trace/deluge_trace.py run --function NAME --host <host>`): it gives cycle-accurate
  instruction trace of one function through a J-Trace PRO, decoded with OpenCSD into cycles per loop block. The PTM
  times branch to branch, so it gives a block's cycles, not how they divide between the instructions inside it.
- **Throwaway experiments** are hand-written bench cases, usually inline asm loops. They separate a loop into its
  parts (loads, arithmetic, stores) so that each cost is measured on its own.

The trace port is 4 bits at 32.5 MHz DDR, about 32 MB/s. A loop tighter than about 12 cycles per branch outruns it. The
decoder resynchronises, and the report counts the overflows.

## Measured costs

Steady state, buffers resident in L1, cycles per 16 bytes (one Q register, four q31 samples):

| Operation | Cycles | MPE TRM issue cycles |
|---|---:|---:|
| NEON load, `vld1` Q (any register count, aligned or not) | 2.9–3.0 | 1–2 |
| NEON store, `vst1` Q (any register count, aligned or not) | **6.5** | 1–2 |
| Integer load, `ldm` (8 registers) | 2.7 | — |
| Integer store, `stm` (8 registers) | 2.8 | — |
| `vqdmulh.s32` Q (no memory) | 3.9–4.6 | 4 |
| Load + `vqdmulh.s32` Q | 5.7–6.5 | — |
| Load + `vqdmulh.s32` + store, Q | 13.2–14 | — |

These numbers explain the cost of a streaming q31 loop:

- **A 32-bit NEON multiply runs at half rate.** The MPE's datapath is 64 bits wide: `VQDMULH.32` (and `VMUL.32`,
  `VMLA.32`) on a Q register occupies it for 4 issue cycles, with a result latency of 7–9 (MPE TRM Table 3.5). The
  16-bit forms take 1–2 issue cycles.
- **A store from NEON registers costs about 6.5 cycles per 16 bytes, and nothing overlaps it.** Integer stores of the
  same bytes cost 2.8, so the L1 store path is not the limit. The cost is NEON-sourced store data reaching the integer
  load/store unit. The instruction form doesn't change it: one, two or four D registers per `vst1`, with or without an
  alignment hint, all cost the same per byte. In a trace, loops without stores run ahead of the integer core for their
  first iterations while the NEON queue fills; loops with stores never do.
- **Loads and arithmetic overlap; the store follows them.** A load-multiply-store loop costs about load+multiply plus the
  store: 13–14 cycles per Q vector, about 3.4 cycles per sample.

## What follows for kernels

1. **Fuse before anything else.** Each kernel run as its own pass over a buffer pays a load and a store of every
   sample, and a NEON store is the dearest step. `Chain<K1, …, Kn>` (`deluge.dsp.drivers:chain`) steps the kernels one
   after another on each sample in one pass, keeping the intermediate values in registers, so the block is loaded and
   stored once. A gain, pan or mix stage belongs in the chain beside the kernel that produces or consumes the signal, as
   `Amplitude` multiplies and accumulates into its output in one pass. A standalone gain pass costs about 3.4 cycles
   per sample, almost all of it memory traffic. On scalar integer kernels a removed pass saves one to four cycles per
   sample ([Chain](#chain)); fusing never turns one kernel's slow loop into a fast one.
2. **Unrolling (`U`) helps little for streaming kernels.** A gain unrolled two, three or four vectors per iteration
   gains at most about 12%. The loop is bound by the multiply's issue rate and the store, not by latency.
3. **Interleaving independent streams (`Linked<K, N>`) is for recursive kernels.** A filter or envelope whose next
   sample depends on its last is latency-bound. N independent streams interleaved hide the latency when N is at least
   the recurrence latency divided by the whole per-lane issue cost: N ≥ latency ÷ (the lane's instructions ÷ about
   1.5, counting 2 cycles per multiply). The divisor is everything a lane issues, not the critical operation's issue
   cycles alone, since the other lanes' whole steps are what fills the wait. `OnePole` LOW_PASS recurs through a sub,
   an `smmulr` and two shifted adds, about 9 cycles, and issues about 4.5 cycles per lane (six instructions, one of them
   the multiply), so N = 2 hides it and the gain flattens beyond N = 2–3 (see [Lanes](#lanes)). On the integer core
   the knee is N = 2–3; a NEON kernel needs 2–3 quadwords in flight. The bench and the trace confirm N on the device,
   for every use.
4. **Prefer 16-bit lanes where the precision allows.** Their multiplies run at full rate and a Q register holds eight
   samples, which also halves the store traffic per sample.
5. **Keep per-block glue out of the loop.** The app inlines only the cheapest calls (an inline threshold of 5), so a
   helper above that stays a call: once per block it costs a few cycles per block, inside the loop that per sample.
   Per-sample code is `[[gnu::always_inline]]`.
6. **A fused frame is one dependency chain; take a stage that only consumes the output off it.** The core overlaps
   little of one frame with the next, so a stage appended to the end of a frame's chain adds its latency to every
   frame. The compressor's level measurement, fused onto the output it had just made, ran 12% slower than the two
   passes it replaced; measuring the frame before instead, independent of the frame's own gain and saturation, took
   about 12 cycles per frame off the wet loop ([Compressor](#compressor)).
7. **Copy only what the loop steps.** The wrappers copy a kernel's State around the loop so that scalar state stays
   in registers, and the compiler copies a large State with NEON loads and stores. A kernel whose State is mostly
   touched once per block (by `prepare` and the events) names its loop's part with `kLoopState`; the compressor's
   per-block cost fell by 100–150 cycles that way. The loop's register allocation moves with it, so bench the whole
   kernel: the compressor's blend loop got 5 cycles per frame faster and its wet loop 4 slower, which nets the wet
   cases −0.4% at n = 32 but +1.2% at 64 and +2.1% at 128. A State the loop cannot hold in registers (a ring, a
   history) is stepped in place with `kStateInPlace` instead ([Delay](#delay)).

## Shared kernel costs

Cycles per sample on the device, `Mono` wrapper, one channel. The bench ran on 5c4df244f (2026-10-09), with the
shared blocks padded off 1 KB multiples:

| Kernel (case) | n=32 | n=64 | n=128 |
|---|---:|---:|---:|
| `ShiftTracker` (`shift_tracker`) | 6.86 | 6.16 | 5.83 |
| `OnePole` LOW_PASS (`one_pole_lp`) | 10.22 | 9.60 | 9.31 |
| `OnePole` ALL_PASS (`one_pole_ap`) | 12.13 | 11.08 | 10.58 |
| `AntialiasedTanh` (`antialiased_tanh`) | 43.42 | 42.69 | 42.38 |
| `Tanh<3>` (`tanh3`) | 17.19 | 16.57 | 16.29 |
| `DryWetBlend` BLEND, `Mono` mixer (`dry_wet_blend`) | 9.02 | 8.24 | 7.87 |

- A single-channel `Mono` run measures a recursive kernel's scalar recursion with its dependency chain; it says
  nothing about the gain from interleaving channels. [Lanes](#lanes) measures that.
- Neither tanh kernel makes a call per sample. `BilinearTableInterpolator::interpolate_signed<Table>` takes its table
  (a built-in `int16_t[R][W]`) at compile time, so the base, the row stride and both log2 sizes are constants: the
  stride folds into the `ldrsh` offsets and every read stays inside one row. `AntialiasedTanh` clamps the input to
  bounds its coefficients precompute, two compares in place of a jump table on the width (the raw `detail::lshift_and_saturate_unknown`'s). `tanh_lookup`
  reads `kTanhSmallTable` through a `constexpr` base pointer.
- What remains is one dependency chain per sample: `AntialiasedTanh` is 40 instructions in about 42 cycles (load,
  clamp, shift, index, four `ldrsh`, `mul`/`mla`, two `smmul`, shift, store), `Tanh<3>` 15 in about 16. Removing
  instructions gains little more. The next lever is interleaving independent chains: adjacent samples of
  `AntialiasedTanh` depend only on their inputs, so two samples or two channels stepped together can overlap. A plain
  loop unroll does not do it: clang lays the copies out back to back, and the A9 does not overlap them itself. Two
  channels through `Stereo` gain 8% ([Lanes](#lanes)).

## Lanes

Cycles per channel-sample on the device for `Linked<K, N>` (`one_pole_x2` and on), each beside its kernel's `Mono` case
from the same image. The bench ran on 5c4df244f (2026-10-09), `DELUGE_DSP_BENCH_CASES=lanes`; the `kernels` list from
the same tree gives the same `Mono` figures to within 0.01.

| Case | Kernel, form | N | n=32 | n=64 | n=128 | against `Mono` at n=128 |
|---|---|---:|---:|---:|---:|---:|
| `one_pole_lp` | `OnePole` LOW_PASS, `Mono` | 1 | 10.20 | 9.59 | 9.30 | |
| `one_pole_x2` | `OnePole` LOW_PASS, op-major | 2 | 6.58 | 6.28 | 6.14 | −34% |
| `one_pole_x4` | `OnePole` LOW_PASS, op-major | 4 | 5.77 | 5.50 | 5.37 | −42% |
| `shift_tracker` | `ShiftTracker<11>` REMOVE, `Mono` | 1 | 6.85 | 6.16 | 5.83 | |
| `shift_tracker_x4` | `ShiftTracker<11>` REMOVE, op-major | 4 | 4.55 | 4.40 | 4.32 | −26% |
| `shift_tracker_x8` | `ShiftTracker<11>` REMOVE, op-major | 8 | 3.63 | 3.50 | 3.44 | −41% |
| `antialiased_tanh` | `AntialiasedTanh` drive 3, `Mono` | 1 | 43.42 | 42.70 | 42.38 | |
| `stereo_antialiased_tanh` | `AntialiasedTanh` drive 3, `Stereo` (lane by lane) | 2 | 39.66 | 39.33 | 39.17 | −8% |
| `mono_gain` | gain, `Mono` | 1 | 7.45 | 6.71 | 6.36 | |
| `stereo_gain` | gain, `Stereo` | 2 | 4.64 | 4.31 | 4.16 | −35% |

- **Every figure here is per channel-sample**, `stereo_gain`'s included: cycles ÷ (K·n·N). A table without the
  `lanes=` field gives `stereo_gain` per frame, twice the figure here.
- **"Op-major" names the form the source asks for, not a different loop.** Over interleaved frames clang compiles the
  op-major and lane-by-lane forms to the same instructions at the shipping flags (`OnePole` at N = 2 and 4,
  `ShiftTracker` at N = 4), so these are the figures of `Linked` at each N, whichever form a kernel takes. Opting in is
  a shape and test guarantee, not a speed-up; another kernel opts in only when a probe shows its op-major loop beating
  lane by lane, or a `Pack` specialisation lane by lane cannot reach.
- **`OnePole` at N = 2 is issue-bound.** The loop is 12 instructions per frame (two `smmulr`, `ldrd`/`strd`, no calls,
  no `muls`), and the PTM trace gives 12 cycles per iteration in 95% of them: one instruction per cycle, with the two
  multiplies' latency hidden. What remains is issue: a loop of the same 12 instructions per frame has measured 11.1
  cycles, with some dual issue. N = 4 (24 instructions, 1.14 per cycle) gains a further 13%. A hand-scheduled asm loop
  reaches 4.4 at N = 4, each multiply placed between ALU operations, where clang's N = 2 loop puts each lane's
  dependent add right behind its own multiply.
- **`OnePole` HIGH_PASS and ALL_PASS run out of registers at N = 4.** Their loop is 34 instructions per frame,
  reloading the coefficient from the stack four times and the end pointer once every frame. LOW_PASS at N = 4 keeps
  everything in registers (24 instructions). Measure HIGH_PASS and ALL_PASS before choosing N = 4 for them.
- **`ShiftTracker` from N = 4 is NEON.** clang vectorises the interleaved frames (`vld1`, `vsub`, `vsra`, `vsub`,
  `vst1`) without being asked, bit for bit. N = 8 keeps two quadwords in flight. The step was issue-bound at 7
  instructions in the scalar loop; one quadword is latency-bound, so the gain comes from the second.
- **`Stereo<AntialiasedTanh>` gains 8%, not more.** Each lane's step is about 40 instructions with six multiplies and
  five loads, and clang lays the two channels' chains out one after the other in an 83-instruction loop that spills
  to the stack, so the core overlaps only the ends of the chains (IPC about 1.06). Software-pipelining adjacent
  samples of one channel, whose steps depend only on their inputs, is the lever for this kernel, not a wider N.

## Chain

Cycles per channel-sample on the device, each pair the same arithmetic as separate passes over the block and as one
`Chain`, bit for bit the same output. The bench ran on 176d20e6b (2026-10-10), `DELUGE_DSP_BENCH_CASES=chain`
(`.superpowers/estate/bench/2026-10-10-176d20e6b.md`). The delay cases build with the flags the delay ships with
(`deluge_dsp_fixed`: ARM mode, `-finline-functions`, no LTO), the others with the app's. The delay cases render in
place, as the delay renders its work block: each block over the one before's output. Out of place is one case, beside
the in-place digital chain.

| Case | Form | n=32 | n=64 | n=128 |
|---|---|---:|---:|---:|
| `delay_feedback_legacy_analog` | stereo response (partial sums, both channels per tap), then a tanh loop, then a high-pass loop | 261.41 | 261.03 | 260.85 |
| `delay_feedback_passes_analog` | `Stereo<FeedbackShaper>`, then `Stereo<WithMode<ShiftTracker<11>, REMOVE>>` | 171.96 | 166.85 | 164.41 |
| `delay_feedback_chain_analog` | `Stereo<Chain<FeedbackShaper, WithMode<ShiftTracker<11>, REMOVE>>>` | 170.23 | 165.12 | 162.56 |
| `delay_feedback_passes_digital` | the two passes, DIGITAL | 21.97 | 16.99 | 14.49 |
| `delay_feedback_chain_digital` | the chain, DIGITAL | 18.25 | 13.38 | 10.94 |
| `delay_feedback_chain_digital_out_of_place` | the chain, DIGITAL, from the input block into the output block | 18.63 | 13.55 | 11.02 |
| `chain3_passes` | `Tanh<3>`, `WithMode<OnePole, LOW_PASS>`, `WithMode<ShiftTracker<11>, REMOVE>`: three `Mono` passes | 34.05 | 32.27 | 31.39 |
| `chain3_fused` | `Mono<Chain<…>>` of the same three | 31.16 | 30.60 | 30.29 |
| `tanh3`, `one_pole_lp`, `shift_tracker` | each stage alone, `Mono` (sum) | 34.15 | 32.32 | 31.41 |

**What a removed pass saves.** Per channel-sample, the passes less the chain, divided by the passes removed:

| Pair | Passes removed | n=32 | n=64 | n=128 | Instructions removed (n=128) |
|---|---:|---:|---:|---:|---:|
| delay, DIGITAL | 1 | 3.72 | 3.61 | 3.55 | 3.5 |
| delay, ANALOG | 1 | 1.73 | 1.73 | 1.85 | 1.5 |
| chain3 | 2 | 1.45 | 0.84 | 0.55 | 4.7 per pass |

- **A removed pass saves its load, its store and its loop overhead**, one to four cycles per sample on the integer
  core. The chain3 passes step independent samples, and the core overlaps them; the fused loop runs each sample's
  stages as one longer dependency chain, so its issue-empty cycles rise (7.86 to 10.10 per sample). The digital delay
  saves more, 3.6 cycles for 3.5 instructions, because its in-place shaper pass is the slow one: its pointer merges into
  a post-indexed store (`str r0, [r5], #8`, after a separate `str` of the right channel), and the next frame's `ldrd`
  is addressed from that store's writeback; the passes' issue-empty cycles are 4.49 per sample against the chain's
  2.68. The NEON-sourced store (6.5 cycles per 16 bytes, [Measured costs](#measured-costs)) is where fusion should pay
  most; no NEON chain is measured yet.
- **The digital feedback chain is one 15-instruction loop per frame**, 11.92 instructions per channel-sample on the
  bench with the block's overhead, with both channels' high-pass memories in registers and one store, the output
  frame's `strd`. In place its one frame pointer is stepped after that store, so the next frame's load address follows
  a pending store; it measures 10.94 against 11.02 out of place (where clang steps both pointers after the store too),
  so the order costs nothing measurable here. Its small-n rows carry the per-block copy of the chain's State in and
  out (two 416-byte `memcpy`s, since `Stereo` runs on a local copy of every lane's State), which the analog
  response's history makes large: 50 words and an index per channel.
- **The analog delay as a chain runs 38% under the stereo form, and the response's direct form is why.**
  `AnalogImpulseResponse` sums its 26 products straight from a mirrored history of the last 25 inputs, so its tap loop
  stores nothing: two `smmlar`s into an even-tap and an odd-tap accumulator, with the next pair's history samples and
  taps loaded behind them, 11 instructions per two taps (10 on the right channel, whose taps load as one `ldrd`). A
  store inside a recurrence's tap loop is itself the cost: in a form that keeps running partial sums, each next load
  waits behind its load→multiply→add→store, about 14 cycles a tap. The stereo form keeps partial sums for both
  channels per tap and stores two per tap; in place its index is stepped between the two stores, and it measures
  260.9, where out of place, with the index stepped before both, it measures 216.9
  (`.superpowers/estate/bench/2026-10-09-81d159c2a.md`). Stepping the pointers before a store helps such a loop, but
  removing the store is the lever. The direct form is bit for bit the partial sums': the same 26 rounded products,
  summed by adds that wrap modulo 2^32, so their order does not matter. `.superpowers/findings/fir-form-spike/`
  measures every form tried, the response alone and end to end.
- **Fusing the analog delay saves about 1.8 cycles per channel-sample** in place. The chain high-passes each shaped
  sample in registers where the passes load, high-pass and store it in a second loop.
- **In place, the analog chain costs about 2 cycles per channel-sample more than out of place, from register
  allocation around its tap loops.** In one image it measures 162.46 in place against 160.50 out of place, with 7.0
  fewer instructions and 8.0 more issue-empty cycles per sample. A PTM trace of both loops puts the difference in the
  code around the tap loops, not in the loops or in the order of a pointer step and a store. Per frame (both
  channels), the tap loops run 18.7 cycles an iteration in place against 18.9 out of place, 2 cycles a frame faster,
  because in place the left channel loads its history and its taps by `ldrd`; the code around them takes 133 cycles
  against 127. In place, clang merges the input and output pointers into one register and spends the register that
  frees differently: it spills the merged pointer and the right channel's input across the left tap loop, reloads
  that input only to write it into the history (a load feeding two stores), and reloads the pointer to store the
  frame and to step it. Out of place it keeps the right input in a register and spills the two pointers. The net is
  3.65 cycles a frame. The trace, disassemblies and bench are in
  `.superpowers/estate/ledgers/dsp-next-chain-minors-evidence/`.
- **The fused analog loop stores the response's history and index and the high-pass memory per channel per frame,
  and spills four values.** Per frame: the input written twice into each channel's history and the advanced index
  (`Stereo` runs on a stack copy of the State, so these are stores to it), each channel's high-pass memory, the output
  frame's `strd`, and four spills: the frame pointer and the next one, the right input, and the left shaped sample,
  which the left high-pass output needs after the right channel's tap loop. Nothing else is stored between the two
  stages; the spills are register pressure from the tap loop's two accumulators, four pipelined loads and two
  pointers. The digital loop keeps both memories in registers. Likewise `Stereo<Chain<OnePole, WithMode<ShiftTracker<11>,
  REMOVE>>>` in HIGH_PASS and ALL_PASS stores the two channels' outputs separately (`str [r10, #4]`, then
  `str [r10], #8`) where LOW_PASS and a bare `Stereo<OnePole>` store one `strd`: one store more per frame, from the
  chain's register pressure (four state registers and a coefficient across both channels).
- **The next lever is the stereo direct form.** One tap loop stepping both channels, each tap loaded once for both,
  measures 144.41 cycles per channel-sample end to end in C, in place as the delay renders, 11% under the in-place
  chain's 162.46 in the same image; out of place it measures 139.67. In place, clang loads each history frame with
  two `ldr`s rather than one `ldrd`, 9 instructions per tap-frame against 8. A chain cannot express it yet: it needs a chain that steps a stereo frame, with a `Packed`/`PerChannel` adaptor for its per-channel
  parts. It is deferred to the mod-FX rewrite (`.superpowers/findings/fir-form-spike/`).
- **The in-place loop's remedy class.** Where a bench shows the in-place stall matters, the remedy is a one-frame
  software pipeline in the `Linked`/`Mono` loop: load frame i + 1 before storing frame i, so the next load's address
  never follows the store. It is not done: the digital delay shows no cost from the order, and the analog delay's
  in-place cost is register allocation around its tap loops (above), which the pipeline would not remove.
- **Bench a component with the flags it ships with, and in place if it ships in place.** Under the app's flags
  as they were measured (Thumb, `-fno-inline-functions`, before the inline threshold of 5) a `std::array` member function is an out-of-line call per use: a response reading
  its taps and history through `std::array` makes calls in every frame, and all three analog forms measure about 600
  cycles per channel-sample that way (`.superpowers/estate/bench/2026-10-09-a202884d7-appflags.md`).
  `AnalogImpulseResponse` reads built-in arrays through plain pointers, so its step makes no call under either flag
  set. A kernel's `step` is `[[gnu::always_inline]]`, but what it
  calls inherits the translation unit's flags.

## Delay

The whole delay block, `DelayProcessor::process`, as the fused `Mono<Delay>` frame loop (read the tape, shape and
high-pass the feedback, mix, write the tapes, per frame) against the delay as separate passes over the block (read,
feedback chain, mix, writes). Cycles per channel-sample, in place over real tapes in SDRAM, with the delay library's
flags (`DELUGE_DSP_BENCH_CASES=delay`). The fused figures are the mean of two runs, all measured on 2026-10-10. The
two images differ in the delay code and in which bench lists they link: the baseline image linked all four case lists
and the fused image links only the delay list, so everything is placed differently. The unchanged
`delay_feedback_chain_*` controls bound that placement effect: they move by at most 0.3% between the images, and the
two fused runs differ by at most 1.7%, so a difference inside ±2% is noise (≈).

| configuration | n=32 before → after (Δ) | n=64 before → after (Δ) | n=128 before → after (Δ) |
|---|---:|---:|---:|
| `native_straight_digital` | 41.88 → 31.43 (-25.0%) | 35.99 → 32.61 (-9.4%) | 35.94 → 31.59 (-12.1%) |
| `native_straight_analog` | 189.02 → 190.88 (+1.0% ≈) | 185.43 → 190.60 (+2.8%) | 182.87 → 189.37 (+3.6%) |
| `native_cross_digital` | 36.25 → 31.70 (-12.6%) | 33.41 → 32.77 (-1.9% ≈) | 31.46 → 31.81 (+1.1% ≈) |
| `native_cross_analog` | 187.99 → 187.87 (-0.1% ≈) | 184.83 → 189.90 (+2.7%) | 182.27 → 188.72 (+3.5%) |
| `res_lo_straight_digital` | 82.22 → 68.46 (-16.7%) | 78.81 → 68.41 (-13.2%) | 74.48 → 66.81 (-10.3%) |
| `res_lo_straight_analog` | 231.78 → 225.75 (-2.6%) | 230.08 → 226.87 (-1.4% ≈) | 226.63 → 224.78 (-0.8% ≈) |
| `res_lo_cross_digital` | 82.13 → 71.92 (-12.4%) | 78.14 → 71.00 (-9.1%) | 75.55 → 71.06 (-5.9%) |
| `res_lo_cross_analog` | 232.08 → 223.93 (-3.5%) | 230.00 → 222.87 (-3.1%) | 227.38 → 223.18 (-1.8% ≈) |
| `res_hi_straight_digital` | 127.62 → 108.06 (-15.3%) | 121.82 → 107.19 (-12.0%) | 119.32 → 107.61 (-9.8%) |
| `res_hi_straight_analog` | 282.20 → 268.34 (-4.9%) | 275.69 → 268.32 (-2.7%) | 269.72 → 263.45 (-2.3%) |
| `res_hi_cross_digital` | 130.67 → 117.79 (-9.9%) | 124.60 → 116.59 (-6.4%) | 118.80 → 113.70 (-4.3%) |
| `res_hi_cross_analog` | 282.09 → 266.00 (-5.7%) | 276.27 → 265.52 (-3.9%) | 270.31 → 260.82 (-3.5%) |
| `growing` | 142.96 → 125.46 (-12.2%) | 139.31 → 120.75 (-13.3%) | 142.45 → 118.28 (-17.0%) |

- **Removing the tape passes saves 4–17% wherever the feedback is cheap**: digital, resampled and growing. Each pass
  removed is a load, a store and a loop over the block; the fused frame reads the tape and writes it back once. At
  n = 32 the passes' per-block overhead weighs more, and native digital drops by a quarter.
- **Native analog is 3–4% slower at n = 64 and 128.** The analog frame is dominated by its two 26-tap response loops,
  whose two accumulators, four pipelined loads and two pointers take most of the registers. The tape pointers, the
  block pointer and index, the read and grow flags and the drive then live on the stack and are reloaded around the
  tap loops every frame. A PTM trace of the native analog loop puts it at ≈ 378 cycles a frame (189 per channel-sample,
  the bench figure): ≈ 185 in the tap loops (9.0–9.3 cycles a two-tap iteration, faster than the chain alone) and
  ≈ 193 around them, where the passes spent ≈ 119 around the chain's tap loops plus ≈ 40 in the tape passes
  (a PTM trace of `DelayProcessor::process`). Issue-empty cycles rise from 35.4 to 38.7
  per channel-sample at n = 128. The lever is the stereo direct form (one tap loop for both channels, see
  [Chain](#chain)), which frees the registers; it is deferred to the mod-FX rewrite.
- **Echoes shorter than a block are correct in every form.** The fused order is the delay line's order, so a delay of
  fewer samples than the block keeps all its echoes, where the separate passes drop those that come round within the
  block (pinned by `delay_frame_order_spec` and `delay_echo_spec`). The two orders agree bit for bit wherever no block
  laps the tape.

**`kStateInPlace`.** The same image with `Delay::kStateInPlace` false (one run, a throwaway build): the 424-byte State
is copied to the stack and back every block, and the high-pass memories stay in registers through the loop. In place
against copied, cycles per channel-sample:

| configuration | n=32 in place / copied | n=64 | n=128 |
|---|---:|---:|---:|
| `native_straight_digital` | 31.43 / 40.42 (+28.6%) | 32.61 / 36.83 (+13.0%) | 31.59 / 33.44 (+5.9%) |
| `native_straight_analog` | 190.88 / 202.19 (+5.9%) | 190.60 / 197.81 (+3.8%) | 189.37 / 194.44 (+2.7%) |
| `native_cross_digital` | 31.70 / 41.38 (+30.5%) | 32.77 / 37.49 (+14.4%) | 31.81 / 34.06 (+7.1%) |
| `native_cross_analog` | 187.87 / 201.45 (+7.2%) | 189.90 / 198.53 (+4.5%) | 188.72 / 195.41 (+3.5%) |
| `res_lo_straight_digital` | 68.46 / 81.08 (+18.4%) | 68.41 / 76.38 (+11.6%) | 66.81 / 72.42 (+8.4%) |
| `res_lo_straight_analog` | 225.75 / 236.86 (+4.9%) | 226.87 / 233.08 (+2.7%) | 224.78 / 228.75 (+1.8%) |
| `res_lo_cross_digital` | 71.92 / 82.52 (+14.7%) | 71.00 / 76.84 (+8.2%) | 71.06 / 74.30 (+4.6%) |
| `res_lo_cross_analog` | 223.93 / 232.08 (+3.6%) | 222.87 / 229.03 (+2.8%) | 223.18 / 227.13 (+1.8%) |
| `res_hi_straight_digital` | 108.06 / 116.69 (+8.0%) | 107.19 / 111.09 (+3.6%) | 107.61 / 109.31 (+1.6%) |
| `res_hi_straight_analog` | 268.34 / 275.53 (+2.7%) | 268.32 / 269.09 (+0.3%) | 263.45 / 263.77 (+0.1%) |
| `res_hi_cross_digital` | 117.79 / 125.66 (+6.7%) | 116.59 / 118.86 (+1.9%) | 113.70 / 112.81 (-0.8%) |
| `res_hi_cross_analog` | 266.00 / 273.04 (+2.6%) | 265.52 / 268.16 (+1.0%) | 260.82 / 262.27 (+0.6%) |
| `growing` | 125.46 / 135.73 (+8.2%) | 120.75 / 126.34 (+4.6%) | 118.28 / 120.76 (+2.1%) |

The A/B is one run, and about 8 of its 39 cells are inside ±2%, so those differences are not distinguishable from
noise. The copy costs more than the in-place loop's per-frame high-pass stores in the rest, and no cell shows it
cheaper outside noise: 6–7% of the native digital loop at n = 128 and 29–31% at n = 32, 3–4% of native analog at
n = 128. A State of hundreds of bytes is stepped in place.

## Filters

Each filter as a voice runs it, and the filter set, as kernels (`Stereo<LowPassLadder<CongNoise>>`,
`Stereo<HighPassLadder>`, `Stereo<Svf>`, mono blocks through `render_lane<0>(…)`) against the hand-written classes
(before). Cycles per channel-sample, `FilterSet::configure` plus the render per block, in place, with the filter
library's flags (`DELUGE_DSP_BENCH_CASES=filters`), all measured on 2026-10-10; the kernel figures are the mean of two
runs. The unchanged `delay_feedback_chain_*` controls move by at most 1.9% between the two images (0.0% for the analog
chain, 0.08–0.34 cps on the digital one), and the two runs agree within 0.09%, so a difference inside ±1.9% is noise
(≈).

| case | n=32 before → after (Δ) | n=64 before → after (Δ) | n=128 before → after (Δ) |
|---|---:|---:|---:|
| `lp12_mono` | 102.67 → 96.52 (-6.0%) | 94.79 → 87.25 (-8.0%) | 90.89 → 82.61 (-9.1%) |
| `lp12_stereo` | 98.52 → 88.89 (-9.8%) | 94.50 → 84.37 (-10.7%) | 92.50 → 81.84 (-11.5%) |
| `lp24_mono` | 106.23 → 100.08 (-5.8%) | 102.12 → 94.52 (-7.4%) | 100.05 → 91.77 (-8.3%) |
| `lp24_stereo` | 101.93 → 94.23 (-7.6%) | 99.72 → 91.37 (-8.4%) | 98.61 → 89.94 (-8.8%) |
| `lpdrive_mono` | 139.27 → 133.63 (-4.0%) | 134.61 → 128.28 (-4.7%) | 132.32 → 125.65 (-5.0%) |
| `lpdrive_stereo` | 132.26 → 129.93 (-1.8% ≈) | 129.89 → 127.00 (-2.2%) | 128.70 → 125.50 (-2.5%) |
| `lpdrive_os_mono` | 248.47 → 225.95 (-9.1%) | 243.22 → 219.94 (-9.6%) | 240.61 → 216.98 (-9.8%) |
| `lpdrive_os_stereo` | 247.16 → 229.34 (-7.2%) | 244.58 → 226.05 (-7.6%) | 243.29 → 224.37 (-7.8%) |
| `hp_mono` | 71.10 → 55.96 (-21.3%) | 66.53 → 51.96 (-21.9%) | 64.27 → 50.00 (-22.2%) |
| `hp_stereo` | 64.66 → 54.41 (-15.8%) | 62.33 → 52.22 (-16.2%) | 61.16 → 51.11 (-16.4%) |
| `svf_band_mono` | 86.06 → 83.76 (-2.7%) | 83.01 → 79.86 (-3.8%) | 81.49 → 77.92 (-4.4%) |
| `svf_band_stereo` | 81.24 → 81.99 (+0.9% ≈) | 79.36 → 79.99 (+0.8% ≈) | 78.43 → 78.99 (+0.7% ≈) |
| `svf_notch_mono` | 81.86 → 80.73 (-1.4% ≈) | 78.92 → 76.85 (-2.6%) | 77.46 → 74.92 (-3.3%) |
| `svf_notch_stereo` | 78.16 → 78.09 (-0.1% ≈) | 76.06 → 76.04 (0.0% ≈) | 75.04 → 75.01 (0.0% ≈) |
| `filterset_hl_stereo` | 165.44 → 147.27 (-11.0%) | 161.48 → 142.86 (-11.5%) | 159.54 → 140.68 (-11.8%) |
| `filterset_lh_stereo` | 165.41 → 146.91 (-11.2%) | 161.46 → 142.73 (-11.6%) | 159.48 → 140.61 (-11.8%) |
| `filterset_par_stereo` | 171.74 → 153.73 (-10.5%) | 167.19 → 148.22 (-11.3%) | 164.97 → 145.85 (-11.6%) |

- **Nothing is slower outside the noise.** The 12 dB and 24 dB ladders gain 5.8–11.5%, the oversampled drive ladder
  7.2–9.8% and the drive ladder without oversampling 1.8–5.0%; the high-pass ladder gains 15.8–22.2%, the SVF up to
  4.4%, and the set on every route 10.5–11.8%.
- **A mode chosen per block is the largest gain.** In the hand-written class the high-pass ladder's saturation is a
  per-sample test of a value that never changes within a block; as a mode (BYPASS, TANH, ANTIALIASED), the
  unsaturated loop runs 39.2 instructions per sample against 55.9, mono.
- **Spills can cost nothing.** The stereo drive ladder's loop is 7–10 instructions per frame longer than the old one
  (the two channels' states spill), yet it runs 2.2–2.5% faster at n ≥ 64: the extra loads and stores issue into
  slots the old loop left empty (issue-empty cycles per sample at n = 128: 44.05 before, 35.04 after). Count cycles,
  not instructions.
- **One lane of a `Stereo` costs a mono block nothing.** Every mono case is as fast as or faster than the dedicated
  mono loops of the hand-written classes; `render_lane<0>(…)` compiles to the same kind of loop on lane 0's State.
- **The stereo SVF is unchanged within the noise**, band sitting at +0.7–0.9% in both runs with 3.7 fewer
  instructions per sample and the same empty issue cycles; unexplained, inside the bound, so not traced.

**The fusion question.** Whether to fuse the filter set into one loop (low-pass, high-pass and fades per sample) rests
on what the passes around the filters cost, since fusion removes those and leaves each filter's own step as it is.

| n | series route, set − its filters alone | parallel route, set − its filters alone | the fade pass while active |
| ---: | ---: | ---: | ---: |
| 32 | −1.4 to −1.7 | +5.1 | 35.2 |
| 64 | −0.7 to −0.9 | +4.6 | 34.4 |
| 128 | −0.4 | +4.8 | 34.0 |

Cycles per channel-sample, stereo: the 24 dB ladder and the high-pass ladder, each alone and as a set; the fade is
`filter_lp24_fading_stereo` (the 24 dB ladder switched off and on each block, so its fade runs over every block) less
`filter_lp24_stereo`.

- **A series route has no pass between its slots to remove.** The set costs less than its filters alone, by one block's
  glue that it pays once instead of twice (the difference halves as n doubles). Fused, it could save the second
  filter's load and store of the block: the one to four cycles per sample a removed integer pass saves
  ([Chain](#chain)), against about 140 for the set.
- **The parallel route's copy and wrapping sum cost 4.6–5.1** per channel-sample. Fusing it would remove them.
- **The fade costs about 33.5 cycles per channel-sample while active**, plus about 107 cycles per block (fitted as
  a + C/2n). Its loop is 16 instructions a sample with no calls: the dry level steps in double (`vcvt.f64.f32`,
  `vmul.f64`, `vcvt.f32.f64`) and the wet level is formed from it in float and converted to Q31, every sample's level
  depending on the last, one serial VFP chain at about two cycles an instruction. Fusing would remove the dry copy and
  the blend's load and store, not the chain, which bit-exactness fixes. The fade runs for 688 channel-sample steps
  after a slot switches on: about 344 stereo frames or 688 mono samples.
- **So fusion buys little.** On the blocks every voice renders, at most a few cycles per sample on the series routes
  and 5 on the parallel route; on a fading block, the copy and a pass, out of the 33.5 the level chain costs. The
  filters' own loops (50–225 cycles per channel-sample) are where the cost is.

## Compressor

`Mono<Compressor>` as `RmsFeedbackCompressor` renders it (after) against the hand-written class it replaced (before):
a saturation loop, a copy of the block for the blend, a blend loop and a level loop. Cycles per channel-sample (cycles
per frame ÷ 2), in place over a loud stereo block past the threshold, fully wet (`wet`) or blended at half (`blend`),
through `render` (the master's channel gains) or `render_volume_neutral`, with the library's flags
(`DELUGE_DSP_BENCH_CASES=compressor`), measured on 2026-10-11 with `set_levels` inlined into the owner's render and the
kernel declaring `kLoopState`. The after figures are the mean of two runs, which agree within 0.12 cycles per
channel-sample (0.15%) on every compressor case and 0.21 (0.13%) on the controls. The unchanged
`delay_feedback_chain_*` controls move by up to 1.6% between the two images (the digital one at n = 32), so a
difference inside ±1.7% is noise (≈).

| case | n=32 before → after (Δ) | n=64 before → after (Δ) | n=128 before → after (Δ) | inst/sample @128 |
|---|---:|---:|---:|---:|
| `wet_render` | 75.63 → 78.27 (+3.5%) | 68.74 → 71.18 (+3.5%) | 65.42 → 67.87 (+3.7%) | 57.8 → 56.6 |
| `wet_neutral` | 75.36 → 78.45 (+4.1%) | 68.53 → 71.31 (+4.1%) | 65.26 → 67.90 (+4.0%) | 57.8 → 56.6 |
| `blend_render` | 84.14 → 80.73 (-4.1%) | 77.20 → 73.81 (-4.4%) | 73.58 → 70.44 (-4.3%) | 70.0 → 63.1 |
| `blend_neutral` | 83.99 → 81.13 (-3.4%) | 76.88 → 73.84 (-4.0%) | 73.44 → 70.46 (-4.1%) | 70.0 → 63.1 |
| control `delay_feedback_chain_analog` | 171.97 → 172.22 | 165.87 → 166.00 | 163.00 → 163.05 | 183.8 → 183.8 |
| control `delay_feedback_chain_digital` | 19.93 → 20.25 | 14.21 → 14.36 | 11.35 → 11.43 | 12.8 → 12.8 |

Fitted as a + C/2n from n = 32 and 128 (n = 64 lands within 0.16):

| | loop, cycles per frame | per block, cycles |
|---|---:|---:|
| wet, before (two loops) | 124.0 | 871 |
| wet, after | 128.8 | 887 |
| blend, before (three loops and a copy) | 140.1 | 901 |
| blend, after | 134.0 | 878 |

- **The blend is 3–4% faster, the wet compressor 3.5–4% slower.** The fused blend loop drops the scratch copy and the
  separate blend pass and runs about 6 cycles per frame faster. The wet loop runs about 5 cycles per frame slower than
  the two loops it replaced. Per block, both now cost about what the hand-written class did.
- **The per-block cost is the State's copy, so only the loop's part is copied.** Copied whole around the loop, the
  compressor's State goes through NEON loads and stores, about 90 cycles per block in a PTM trace; stepped in place,
  the loop stores eight State words every frame instead. The kernel declares `kLoopState`, so the wrapper copies only
  `Compressor::Loop` (gains, saturators, detectors, `pending`, the 64-bit sum) with integer loads and stores: 887
  cycles per block against 1033 for the whole copy (wet), 878 against 980 (blend). `finish_level` measuring the
  block's last frame costs about 15 cycles.
- **The loops' register allocation moves with the code around them.** With the partial copy the blend loop runs about 5
  cycles per frame faster than with the whole copy, and the wet loop about 4 slower: its arithmetic is unchanged, but it
  carries 4 more `mov`s and stores its output frame as two `str` where it had one `strd` (113 instructions against 109,
  counted the same way). Inlining `set_levels` against calling it shifts them too: the wet loop gains an instruction but
  spills 4 fewer words per frame, and the blend loop gains 4 instructions. `seed` runs only after a reset, and
  `finish_level` calls `logf` and `sqrtf`; the render tail-calls it.
- **Measured on the output it had just made, the level measurement cost 12%.** That form (before the measurement ran
  one frame behind) ran the wet cases 11.7–13.5% and the blend cases 1.3–3.7% slower than before, with 4 fewer
  instructions per channel-sample but 8.6 more issue-empty cycles per channel-sample on wet. Each frame was one
  dependency chain: the gain multiply, the table lookup, the interpolation, then the detector, the square and the
  64-bit add. Measuring the frame before takes the measurement off that chain, and the wet loop fell from about 138 to
  126 cycles per frame. The 64-bit sum's conversion to float, through two words and an exact double rather than the
  library's 64-bit integer conversion, saves about 65 cycles more per block.
- **The loops call nothing.** With the shipping flags, neither loop has a call, a `muls` or an out-of-line accessor;
  each stores only its output frame (two `str`) and its spills: 17 stack loads and stores per frame in wet, 27 in
  blend. The level's 64-bit sum is among the spills.

## Mod FX

`effects::ModFx` (`Mono<ModFx<CongNoise>>`) as the app renders it (after) against `ModFXProcessor`, which rendered each
frame through out-of-line calls (before): `processModFXBuffer<type>` calling `processOneModFXSample<type, stereo>`,
`processModLFOs` and `LFO::render`, a `std::variant` visit with a call per wave. Cycles per channel-sample, a sounding
block with the knobs at rate `0x00a00000`, depth `0x40000000`, offset and feedback `0x20000000`
(`DELUGE_DSP_BENCH_CASES=mod_fx`), on 2026-10-11. The figures are the minimum of the runs of each image: two before,
four after. Before, some cases land on one of two levels 10–20% apart run to run (chorus_mono, chorus_stereo_mono, the
warblers and the phaser). With two runs the minimum is the lowest figure seen, not necessarily the lower level:
`chorus_stereo_mono` at n = 128 sat on the higher level in both runs (91.94), and the warblers' baselines may too. The
after runs agree within 0.9% on every mod FX case at every size, and the `delay_feedback_chain_*` controls, which the
change does not touch, within 0.1% of the baseline.

| case | n=32 before → after (Δ) | n=64 before → after (Δ) | n=128 before → after (Δ) | after, run to run |
|---|---:|---:|---:|---:|
| `chorus_stereo` | 82.70 → 40.85 (-50.6%) | 81.27 → 37.65 (-53.7%) | 80.52 → 36.08 (-55.2%) | 0.6% |
| `chorus_stereo_stereo` | 82.68 → 40.84 (-50.6%) | 81.25 → 37.66 (-53.6%) | 80.51 → 36.08 (-55.2%) | 0.6% |
| `chorus_mono` | 78.64 → 30.87 (-60.7%) | 76.51 → 27.67 (-63.8%) | 75.79 → 26.08 (-65.6%) | 0.9% |
| `chorus_stereo_mono` | 78.73 → 30.88 (-60.8%) | 76.48 → 27.68 (-63.8%) | 91.94 → 26.08 (-71.6%) | 0.7% |
| `dimension_stereo` | 86.50 → 37.77 (-56.3%) | 84.21 → 34.56 (-59.0%) | 83.24 → 33.07 (-60.3%) | 0.5% |
| `dimension_mono` | 86.56 → 37.92 (-56.2%) | 83.68 → 34.56 (-58.7%) | 83.14 → 33.08 (-60.2%) | 0.3% |
| `flanger_stereo` | 90.21 → 39.03 (-56.7%) | 88.48 → 35.83 (-59.5%) | 87.39 → 34.22 (-60.8%) | 0.7% |
| `flanger_mono` | 80.66 → 35.26 (-56.3%) | 78.65 → 32.06 (-59.2%) | 77.35 → 30.47 (-60.6%) | 0.4% |
| `warble_stereo` | 181.64 → 51.84 (-71.5%) | 164.44 → 48.53 (-70.5%) | 180.81 → 46.87 (-74.1%) | 0.4% |
| `warble_mono` | 150.01 → 52.47 (-65.0%) | 165.01 → 49.14 (-70.2%) | 162.73 → 47.48 (-70.8%) | 0.5% |
| `phaser` | 119.85 → 107.81 (-10.0%) | 117.78 → 105.40 (-10.5%) | 117.27 → 104.20 (-11.1%) | 0.1% |
| `control delay_feedback_chain_analog` | 171.48 → 171.46 (-0.0%) | 165.73 → 165.72 (-0.0%) | 162.86 → 162.86 (+0.0%) | 0.0% |
| `control delay_feedback_chain_digital` | 19.93 → 19.92 (-0.1%) | 14.21 → 14.20 (-0.1%) | 11.35 → 11.35 (+0.0%) | 0.1% |

Fitted as a + C/2n from n = 32 and 128, the stereo chorus costs about 69 cycles per frame and 405 cycles per block.

- **The saving is the calls.** Before, `processModFXBuffer`'s loop alone was 69 instructions with 7 calls, ahead of the
  sample's 38–55 instructions and the LFO's visit. In `effects::ModFx::render` a ring mode's loop is 56–72
  instructions, the warblers' 114 (a second warbler and the noise refresh), and the phaser's 65 around an
  18-instruction stage loop. The table's chorus, dimension and flanger cases run 50.6–60.8% faster, except chorus_mono
  and chorus_stereo_mono at 60.7–71.6% (the top of that range is against a baseline on its higher level); the warblers
  run 65.0–74.1% faster.
- **The phaser gains least (10–11%).** Its six allpass stages are a dependent chain per frame that removing calls does
  not shorten.
- **The loops' shape.** At the shipping flags minus `-flto=thin` (Thumb-2), no loop has a `muls` or an out-of-line
  accessor; the sine LFO's table interpolation is `mul.w` and `mla`. Stores go to the frame, the ring slot, the phaser's
  memories, the warblers' noise state and spills. No loop has a call, `Mode::WARBLE_MONO` included: its second
  warbler's value goes to an unused local, not to `std::ignore`, whose assignment would be a call where only always_inline functions inline.
- **The block's fixed cost is about 405 cycles, over half of it the State copy.** For the stereo chorus the fit from
  n = 32 and 128 gives 407 cycles per block and 69 per frame. About 590 instructions run outside the loop: `Mono` copies
  the 100-byte State in and out with `__aeabi_memcpy4`, which `compiler_builtins` implements as six instructions per
  word (about 185 each way, not NEON), and about 215 instructions of out-of-line glue remain (`is_ring_type`,
  `mod_fx_mode`, the settings compare, `coefficients`, `holdsRing`, the span accessors, `prepare`, the mode dispatch).
  With the State stepped in place the fixed cost is 194, so the copies are about 213 cycles and the glue about 194.
- **The traits do not pay here.** `kStateInPlace` removes the copies, but the loops then store `write`, `phase` and
  the warbler words every frame and the output may alias them: chorus_mono and flanger_stereo gain 9 and 16 cycles per
  frame and are 14% and 20% slower at n = 128 (chorus_stereo_mono, chorus_mono's twin, 14%), against 2 to 15% faster
  elsewhere. `kLoopState` leaves out only `wave` (a 96-byte copy still through `memcpy4`) and moves the fixed cost up
  (432), as does a 16-byte-aligned State copied with `vld1`/`vst1` (430). A loop's cost per frame moves by up to 14%
  with any change to its inputs, so none of the three is kept. The lever left, unmeasured, is a kernel that holds in
  registers only the few words its loop updates.
- **Code size.** `effects::ModFx::render` is 2,720 bytes in the device image, one function for all eight loops. Against
  the old code, measured as the summed extents of the functions in the two non-LTO objects at the shipping flags minus
  `-flto=thin`: `ModFXProcessor::processModFX` (391 B) and its six `processModFXBuffer<type>` instantiations (115–155 B
  each) are 1,281 B, but they call the per-sample, setup and LFO functions, so the whole of `ModFXProcessor` in that
  object is 3,298 B. The new `render` is 2,703 B there, and 2,930 B with `coefficients` (227 B), which does the old
  setup's work. The old LFO visit machinery (`LFO::render`'s `std::variant` visit) is outside both figures.

## Granular

`effects::Granular` (`Mono<Granular<CongNoise>>`, one frame kernel) as the app renders it (after) against
`GranularProcessor`, which rendered each frame through `processOneGrainSample` (after `processGrainFX` called it, with
`GrainBuffer::operator[]` calls and a division) (before). Cycles per channel-sample at rate `0x10000` (a grain every
1,242 frames), mix `0x40000000`, density `-/+0x60000000` (sparse: two or three of the eight grains sound; dense: nearly
all), pitch randomness 0 or `0x7fffffff`, 120 BPM, ring run past 66,000 frames (`DELUGE_DSP_BENCH_CASES=granular`), on
2026-10-11. The figures are the minimum of four runs of each image; the last column is the after spread (max - min) in
cycles, worst size. The `delay_feedback_chain_*` and `calibration_loop` controls, which the change does not touch, agree
with the baseline to 0.1%.

| case | n=32 before -> after (delta) | n=64 before -> after (delta) | n=128 before -> after (delta) | after spread |
|---|---:|---:|---:|---:|
| `sparse_unison` | 148.76 → 130.26 (-12.4%) | 145.69 → 121.46 (-16.6%) | 151.97 → 123.92 (-18.5%) | 1.46 |
| `sparse_random` | 179.05 → 160.03 (-10.6%) | 178.23 → 155.35 (-12.8%) | 177.97 → 152.20 (-14.5%) | 1.66 |
| `dense_unison` | 333.43 → 329.47 (-1.2%) | 346.42 → 336.02 (-3.0%) | 341.92 → 329.27 (-3.7%) | 8.54 |
| `dense_random` | 346.66 → 345.10 (-0.5%) | 337.32 → 333.56 (-1.1%) | 360.52 → 352.17 (-2.3%) | 12.10 |
| `control delay_feedback_chain_analog` | 171.45 → 171.44 (-0.0%) | 165.71 → 165.72 (+0.0%) | 162.86 → 162.86 (+0.0%) | 0.03 |
| `control delay_feedback_chain_digital` | 19.92 → 19.91 (-0.1%) | 14.19 → 14.20 (+0.1%) | 11.35 → 11.35 (+0.0%) | 0.03 |

- **Sparse grains gain 11-19%; dense ones are about level.** The saving is the per-frame calls. A sparse
  case runs 116 instructions per channel-sample against 142 before; a dense one runs 222 against 221, since eight taps
  of the same arithmetic dominate. The dense cases carry about 125-150 data-cache stall cycles per sample and about
  1.1-1.4 L1 refills, the same before and after, so the kernel does not remove them; the cause is inferred, not
  isolated: each tap reads the 512 KB ring, far larger than the L1. The dense spread (8-12 cycles after, against 1-3.4
  before) is wider than the sparse (1.5), and the 0.5-4% dense deltas are within it: dense is about level.
- **The loop's shape.** At the shipping flags minus `-flto=thin` (Thumb-2), the frame loop of
  `effects::Granular::render` is 149 instructions plus a 5-instruction branch to the grain start, with no call, no
  `muls`, 3 `mul.w`/`mla`, 16 stack loads and 6 stack stores. An active tap is 53 instructions and a silent grain 5. The
  one call is `start_grain` (`[[gnu::noinline]]`, 636 B): a grain starts once per `period` frames, 0.08% of frames at
  the benchmark's rate, about one block in ten at n = 128. Before, `processOneGrainSample` was 112 instructions with 6
  calls (`__aeabi_uidivmod`, four `GrainBuffer::operator[]`, `setupGrainsIfNeeded`) and `processGrainFX` called it and
  `AudioEngine::feedReverbBackdoorForGrain` for every frame. The high-water mark is a comparison.
- **`kStateInPlace` is kept.** The kernel steps its 330-byte State where it lives. The copied form (the trait removed)
  moves the State in and out through two `__aeabi_memcpy4` calls and the loop addresses a stack copy (24 stack loads
  and 14 stores a frame loop against 16 and 6); against in place it is slower in every case, two runs:

  | case | n=32 in place → copied | n=64 | n=128 | spread |
  |---|---:|---:|---:|---:|
  | `sparse_unison` | 130.26 → 139.20 (+6.9%) | 121.46 → 127.24 (+4.8%) | 123.92 → 126.61 (+2.2%) | 1.43 |
  | `sparse_random` | 160.03 → 170.25 (+6.4%) | 155.35 → 160.52 (+3.3%) | 152.20 → 155.40 (+2.1%) | 0.43 |
  | `dense_unison` | 329.47 → 340.44 (+3.3%) | 336.02 → 343.41 (+2.2%) | 329.27 → 332.15 (+0.9%) | 1.27 |
  | `dense_random` | 345.10 → 356.78 (+3.4%) | 333.56 → 339.66 (+1.8%) | 352.17 → 355.90 (+1.1%) | 0.27 |
  | `control analog chain` | 171.44 → 171.45 (+0.0%) | 165.72 → 165.71 (-0.0%) | 162.86 → 162.85 (-0.0%) | 0.01 |
  | `control digital chain` | 19.91 → 19.91 (+0.0%) | 14.20 → 14.20 (+0.0%) | 11.35 → 11.35 (+0.0%) | 0.01 |

  The copy costs 530-690 cycles a block (the fixed-cost gap of two-point fits).
- **Code size.** Measured as the summed extents of the functions in the two non-LTO objects at the shipping flags minus
  `-flto=thin`: `GranularProcessor.cpp.o` is 2,130 B of text (`setupGrainsIfNeeded` 610, `setupGrainFX` 342,
  `processOneGrainSample` 322, `processGrainFX` 274); `effects::Granular`'s object is 2,962 B (`render` 716,
  `start_grain` 636, the kernel's `prepare` 360, `Mono<Granular>`'s constructor 272, the component's `commit` 166,
  `finish` 84 and `prepare` 68). The after object holds the allocation and type-change paths that lived in
  `ModControllableAudio` and the owners before, so the two are not like for like.

## Stutter

`effects::Stutter` (`Mono<Stutter>`, one frame kernel over a tape the component owns, four modes) as the app renders it
(after) against the global `Stutterer::processStutter`, one loop per phase with the native/resampled and direction
choices made per frame (before). Each block also computes the rate from the stutter-rate param, as the owner does, in
both. Cycles per channel-sample; recording cases begin at the stutter-rate param `-0x40000000` (a 14,700-frame tape,
recording throughout the run), playing cases at `0` (a 918-frame tape recorded untimed), resampled cases with the param
moved `0x08000000` off the tape's native rate; 18,700,000 tick inverse, magnitude 1 (`DELUGE_DSP_BENCH_CASES=stutter`),
on 2026-10-12. The figures are the minimum of four runs of each image; the last column is the after spread (max - min)
in cycles, worst size.

| case | n=32 before → after (delta) | n=64 before → after (delta) | n=128 before → after (delta) | after spread |
|---|---:|---:|---:|---:|
| `control calibration` | 0.59 → 0.58 (-1.7%) | 0.30 → 0.30 (+0.0%) | 0.15 → 0.15 (+0.0%) | 0.01 |
| `control calibration_loop` | 32.10 → 32.10 (+0.0%) | 32.04 → 32.03 (-0.0%) | 32.02 → 32.02 (+0.0%) | 0.02 |
| `control delay_feedback_chain_analog` | 171.47 → 171.64 (+0.1%) | 165.73 → 165.81 (+0.0%) | 162.87 → 162.90 (+0.0%) | 0.02 |
| `control delay_feedback_chain_digital` | 20.05 → 20.10 (+0.2%) | 14.27 → 14.29 (+0.1%) | 11.38 → 11.39 (+0.1%) | 0.01 |
| `stutter_play_native` | 27.92 → 15.62 (-44.1%) | 25.70 → 13.04 (-49.3%) | 24.59 → 11.77 (-52.1%) | 0.03 |
| `stutter_play_resampled` | 59.33 → 40.59 (-31.6%) | 56.25 → 36.08 (-35.9%) | 54.79 → 33.94 (-38.1%) | 0.37 |
| `stutter_record_native` | 37.72 → 25.50 (-32.4%) | 35.86 → 23.13 (-35.5%) | 34.95 → 21.92 (-37.3%) | 0.25 |
| `stutter_record_resampled` | 177.73 → 183.67 (+3.3%) | 176.64 → 178.28 (+0.9%) | 175.08 → 176.01 (+0.5%) | 0.34 |

- **Play and native record gain 32-52%.** The kernel's loop is chosen once per block, so a native play step is the
  head's move and a copy (840 instructions a block of 128 frames against 1,394 before), and a resampled play no longer
  branches on the tape's form each frame. Native recording drops the same per-frame form test and the strengths'
  dispatch.
- **Resampled recording is level.** Its cost is the tape's triangle write (`DelayTape::write_slowed_down`), which both
  run unchanged: 4% fewer instructions, a little more data-cache stall, and +0.5% at n=128 to +3.3% at n=32, a
  per-block cost of about 400 cycles in the component's configure and finish check against a 23,000-cycle block.
- **The first baseline measured nothing.** The bench runs before the app's start-up fills the params' neutral values,
  so the stutter rate was about 0 and every case recorded a resampled tape of the largest size; the cases now fill them
  (`functionsInit`) and begin at the rates above, and a probe on the device confirmed each case's phase, form and tape
  size before these runs.

## Chains

Each home's effect chain runtime (`effects::FxSection`, `TrackChain`, `MasterChain`) against the same sequence written
out over the same components (`bench/reference_chains.h`), in one image (`DELUGE_DSP_BENCH_CASES=fx_chains`), on
2026-10-13. Settings: chorus, a ringing digital delay (feedback `0x30000000`, unsynced), EQ off flat, bitcrush and
sample-rate reduction on, compressor on (threshold `0x40000000`); a track chain's saturation and both filters and the
master's filters on; the owner's delay working state set up in each block. The figures are cycles per channel-sample,
the minimum of four runs; the last column is the spread (max - min), runtime / reference, worst size.

| case | n=32 reference → runtime | n=64 reference → runtime | n=128 reference → runtime | spread |
|---|---:|---:|---:|---:|
| `control calibration_loop` | 32.10 | 32.05 | 32.02 | 0.01 |
| `fx_chain_sound` | 240.71 → 242.51 (+0.7%) | 214.02 → 214.33 (+0.1%) | 200.36 → 200.58 (+0.1%) | 0.61 / 0.27 |
| `fx_chain_clip` | 443.33 → 442.97 (-0.1%) | 405.86 → 405.57 (-0.1%) | 386.81 → 386.62 (-0.0%) | 0.46 / 0.39 |
| `fx_chain_master` | 398.95 → 398.60 (-0.1%) | 364.20 → 363.77 (-0.1%) | 346.14 → 346.28 (+0.0%) | 0.59 / 0.42 |

- **The call layer costs nothing measurable.** The track chain's tap and the master's between are template parameters,
  inlined; the runtimes make the same component calls as the sequence.
- **The `FxSection` is +0.7% at n=32** (about 115 cycles a block), beyond its spread: it copies its 100-byte
  `FxInputs` each block to put the setting's mod FX type in. At n=128 it is level.

## Effects components

The chains with the bitcrush, EQ and send-and-volume as kernels of the DSP library (`BitDepth` and `SampleRateReducer`,
`ShelfPair`, `SendAndVolume` with the reverb send in its loop) and the reverb return's duck in `effects::Reverb`
(after, image 2f5780ba0) against the chains before them (before, image f6815eac9), on 2026-10-29: `fx_chains` at the
settings above, and `reverb` (after image 53b55f477; the reverb path is the same in both). Cycles per channel-sample,
the minimum of the runs of each image (five before and three after for `fx_chains`, three and two for `reverb`), run
interleaved; the last column is the after spread (max - min), worst size.

| case | n=32 before → after (delta) | n=64 before → after (delta) | n=128 before → after (delta) | after spread |
|---|---:|---:|---:|---:|
| `control calibration_loop` | 32.10 → 32.07 (-0.1%) | 32.03 → 32.03 (+0.0%) | 32.02 → 32.01 (-0.0%) | 0.04 |
| `control delay_feedback_chain_digital` | 19.95 → 19.92 (-0.2%) | 14.21 → 14.21 (+0.0%) | 11.35 → 11.35 (+0.0%) | 0.02 |
| `fx_chain_sound` | 239.35 → 237.67 (-0.7%) | 214.16 → 208.44 (-2.7%) | 201.32 → 193.81 (-3.7%) | 0.80 |
| `fx_chain_clip` | 434.20 → 435.90 (+0.4%) | 395.61 → 391.41 (-1.1%) | 376.07 → 369.32 (-1.8%) | 3.04 |
| `fx_chain_master` | 388.96 → 387.42 (-0.4%) | 353.82 → 348.99 (-1.4%) | 335.75 → 328.56 (-2.1%) | 1.82 |
| `reverb_freeverb` | 253.59 → 253.50 (-0.0%) | 250.76 → 250.60 (-0.1%) | 249.83 → 249.61 (-0.1%) | 0.18 |
| `reverb_mutable` | 176.12 → 176.07 (-0.0%) | 175.03 → 174.99 (-0.0%) | 174.51 → 174.49 (-0.0%) | 0.07 |
| `reverb_digital` | 214.69 → 214.68 (-0.0%) | 213.87 → 213.80 (-0.0%) | 213.73 → 213.59 (-0.1%) | 0.28 |

- **The send belongs in the gains' loop.** With the reverb send as its own pass ahead of the gains (a loop over the
  block, then `Mono<SendAndVolume>`), the chains ran 2.4-5.6% slower than before: every frame was read twice. With
  the send in the kernel's loop, as a cursor its SEND modes advance (`Granular`'s shape), the chains are level at
  n=32 (the track chain's +0.4% is inside its spread) and 1-4% faster from n=64.
- **The reverb return is level.** The duck's move into `effects::Reverb` changes nothing the reverb renders per frame.

## Reverb

`effects::Reverb` (`Mono<Freeverb>` and `Mono<Plate>` over one buffer, the model chosen per block) as the app renders it
(after) against the engine's old reverb, a `std::variant` of three classes behind virtual knobs and `std::visit`
(before). Each case is the song reverb's block as `renderReverb` makes it: the model built afresh at the boot song's
knobs, both return levels 2^29, over the lanes output in place (`DELUGE_DSP_BENCH_CASES=reverb`), on 2026-10-29, after
image d068b23c3. Cycles per channel-sample, the minimum of four runs of each image; the last column is the after spread
(max - min), worst size.

| case | n=32 before → after (delta) | n=64 before → after (delta) | n=128 before → after (delta) | after spread |
|---|---:|---:|---:|---:|
| `control calibration_loop` | 32.11 → 32.11 (+0.0%) | 32.04 → 32.03 (-0.0%) | 32.02 → 32.01 (-0.0%) | 0.02 |
| `control delay_feedback_chain_analog` | 171.94 → 171.46 (-0.3%) | 165.96 → 165.71 (-0.2%) | 162.98 → 162.86 (-0.1%) | 0.01 |
| `control delay_feedback_chain_digital` | 20.34 → 19.89 (-2.2%) | 14.41 → 14.18 (-1.6%) | 11.45 → 11.34 (-1.0%) | 0.01 |
| `reverb_freeverb` | 276.94 → 252.33 (-8.9%) | 275.15 → 249.88 (-9.2%) | 274.78 → 249.02 (-9.4%) | 0.29 |
| `reverb_mutable` | 567.58 → 175.92 (-69.0%) | 564.00 → 174.91 (-69.0%) | 562.18 → 174.52 (-69.0%) | 0.32 |
| `reverb_digital` | 849.13 → 214.68 (-74.7%) | 843.80 → 213.74 (-74.7%) | 841.48 → 213.45 (-74.6%) | 0.19 |

- **The plates gain 69-75%.** The old Mutable and Digital loops called `toQ31Saturating` and the `FxEngine` line and
  context helpers out of line every frame under the app's `-fno-inline-functions` of the measurement (eight to nine calls per frame); the plate
  kernel's helpers are `[[gnu::always_inline]]`, so each frame loop has no call and no `muls`, and the LFO's step is
  `vmul`/`vsub`/`vadd.f32` on `d` registers. Mutable reads 169.4 at n=128 in an image built two commits earlier with
  the same plate code: a placement effect of about 3%.
- **Freeverb gains 9%, from two measured choices.** As first written, with its combs and allpasses in loops over the
  layout table and its State stepped in place, it ran at 332 cycles (+21%): the old code was fully unrolled. Unrolling
  them at compile time (each line's base an immediate) brought it to 277 in place, and copying the State into registers
  for the block to 249. Stepping the plate's State in place instead costs it 9-19%, so both States are copied.
- **The controls move by 0.1-2.2%**, the bound on placement noise between the two images.

### Freeverb in NEON

Freeverb as a block-staged kernel (`Freeverb::process`, from upstream's vectorised freeverb) against the scalar frame
kernel above, on 2026-11-09, one run of each image (cycle counts on the rig are deterministic). The output is bit-exact
with the frame kernel: `freeverb_kernel_spec`'s recorded workloads pass on the host and under qemu on ARM.

| case | n=32 before → after (delta) | n=64 before → after (delta) | n=128 before → after (delta) |
|---|---:|---:|---:|
| `control delay_feedback_chain_analog` | 174.58 → 174.60 (+0.0%) | 168.78 → 168.79 (+0.0%) | 165.89 → 165.89 (+0.0%) |
| `control delay_feedback_chain_digital` | 20.96 → 20.97 (+0.0%) | 15.23 → 15.23 (+0.0%) | 12.36 → 12.36 (+0.0%) |
| `reverb_freeverb` | 251.98 → 165.64 (-34.3%) | 249.81 → 151.47 (-39.4%) | 248.79 → 147.69 (-40.6%) |
| `reverb_mutable` | 179.82 → 176.16 (-2.0%) | 179.08 → 175.82 (-1.8%) | 178.56 → 175.19 (-1.9%) |
| `reverb_digital` | 226.67 → 221.40 (-2.3%) | 225.93 → 220.72 (-2.3%) | 225.67 → 220.40 (-2.3%) |

- **Four lines per vector.** Each group of four combs loads four frames from each line, sums them as the output,
  transposes so each vector holds one frame of the four combs, steps the filter stores across the lanes, and
  transposes back to store. Each channel's four allpasses run in series on four frames at once. Instructions per
  channel-sample fall from 251 to 83 at n=128.
- **Lines run on past their end.** Each line has 128 words after it (`kOverhang`, 12 KB in all, inside the plate's
  larger ring in the shared buffer), so a pass runs every line straight through and copies the overhang back to the
  start afterwards, with no per-sample wrap test.
- **Halves for the even values.** The filter stores and the cross-mixed channels are even, so `vqrdmulh` of their
  halves gives the scalar's rounded high word exactly; the line samples take `mul_r` (`vmull`, `vrshrn`).
- **The plates move by 2%**, placement between the two images (they share `effects::Reverb::render`).

### Send and volume in NEON

`SendAndVolume` as a block-staged kernel (`SendAndVolume::process`, four frames to a pair of vectors, from upstream's
#5256) against the frame kernel, on 2026-11-11: `fx_chains`, three runs of each image, the minimum of each; the last
column is the after spread (max - min), worst size. The output is bit-exact with the frame kernel:
`send_and_volume_kernel_spec`, against the frozen send-and-volume across every block size, passes on the host and under
qemu on ARM.

| case | n=32 before → after (delta) | n=64 before → after (delta) | n=128 before → after (delta) | after spread |
|---|---:|---:|---:|---:|
| `control calibration_loop` | 32.16 → 32.16 (+0.0%) | 32.07 → 32.07 (+0.0%) | 32.03 → 32.04 (+0.0%) | 0.01 |
| `control delay_feedback_chain_digital` | 20.95 → 20.98 (+0.1%) | 15.23 → 15.23 (+0.0%) | 12.41 → 12.36 (-0.4%) | 0.35 |
| `fx_chain_sound` | 220.76 → 218.49 (-1.0%) | 198.71 → 196.31 (-1.2%) | 187.74 → 184.79 (-1.6%) | 0.48 |
| `fx_chain_clip` | 395.32 → 393.67 (-0.4%) | 367.78 → 365.59 (-0.6%) | 353.64 → 351.12 (-0.7%) | 0.24 |
| `fx_chain_master` | 351.61 → 351.45 (-0.0%) | 326.18 → 325.38 (-0.2%) | 313.01 → 312.11 (-0.3%) | 0.33 |

- **Two frames' gains in one vector.** The left and right gains of frames f and f + 1 step together by twice the
  per-frame step; each product is `vmull.s32` then `vshrn.i64 #32`, the frame arithmetic's high word. The send sums
  four frames' channels with two `vpadd.i32` and adds them to the reverb input as one vector.
- **The gain is a small share of each chain**, so the chains move by 0.3-1.6% at n=128; the master chain at n=32 is
  inside its spread.

## DX7

The `dx7` list (`DELUGE_DSP_BENCH_CASES=dx7`) times one voice's block through the voice adapter, as a sound renders it:
the patch's LFO, then pitch, control and the six operators. Before: the engine at a44d9e98f. After: f3e819d1f, where
every operator is a kernel of the DSP library walked by `dx7::Graph`, and the device renders the modern ops with no input or a
bus input through the same NEON kernel as before (`fixed/dx7/neon_fm_kernel.s`), every other build through the Argon
step bit-exact with it (`dx7::ModernVectorOperator`). Cycles per sample, one run of each image.

| case | n=32 before → after (delta) | n=64 before → after (delta) | n=128 before → after (delta) |
|---|---:|---:|---:|
| `control calibration_loop` | 32.11 → 32.08 (-0.1%) | 32.04 → 32.02 (-0.1%) | 32.02 → 32.02 (+0.0%) |
| `control delay_feedback_chain_analog` | 171.46 → 171.72 (+0.1%) | 165.71 → 165.77 (+0.0%) | 162.86 → 162.93 (+0.0%) |
| `control delay_feedback_chain_digital` | 19.87 → 20.06 (+1.0%) | 14.17 → 14.27 (+0.7%) | 11.34 → 11.39 (+0.4%) |
| `dx7_modern_alg1` | 153.38 → 152.13 (-0.8%) | 113.71 → 112.30 (-1.2%) | 95.74 → 94.93 (-0.8%) |
| `dx7_modern_alg32` | 162.33 → 161.63 (-0.4%) | 109.70 → 108.97 (-0.7%) | 85.61 → 84.96 (-0.8%) |
| `dx7_mki_alg1_fb` | 244.18 → 244.64 (+0.2%) | 208.41 → 205.42 (-1.4%) | 189.44 → 185.11 (-2.3%) |
| `dx7_mki_alg4_fb3` | 235.89 → 242.20 (+2.7%) | 204.96 → 209.27 (+2.1%) | 186.61 → 190.22 (+1.9%) |

- **Per block and per sample, measured apart.** A line fitted through each case's cycles and retired instructions at
  n = 32, 64 and 128 splits its cost into a per-block intercept and a per-sample slope; instructions are counted, so
  they do not move with placement. Before the fixes below, every case's slope matched or beat the old engine's and its
  intercept was 835-1003 instructions (720-1010 cycles) higher. Now the modern cases' intercepts match the old
  engine's (+10 and +35 instructions, -33 and -5 cycles) with slopes 0.6-0.7 cycles per sample lower. MkI pays 108-196
  cycles more per block (its ops go through `Mono<Operator>`, which takes each op's gains again in `prepare`) and
  algorithm 1 gets it back per sample (-5.9 cycles); algorithm 4's 2% is its fused stack's per-sample cost (+2.7
  cycles per sample), not the block's.
- **Where the block's cost was.** PTM traces of the per-block functions (`tools/deluge_trace`, algorithm 32 alone so
  every op renders in the kernel and nothing overflows the trace port) placed it, old engine against new:
  - each op's gain ramp (an exp2 lookup and a divide) was taken three times per block, for the gate, for the kernel
    call and to move the op's held state on; `Graph` now takes it once (`hold_op`);
  - each op's envelope settings were rebuilt from the patch's bytes every block, eight unaligned bytes assembled with
    shifts among spills; a block now keeps the configured settings and sets only the extra rate, since the rest
    changes only at note-on, release and retune (which a patch change calls);
  - each block copied the patch's 156 bytes and clamped them through `dx7::sanitise`, which the app's
    `-fno-inline-functions` of the measurement left as calls to `std::min` and `std::array::operator[]` (196 instructions for 17
    clamps); the voices now read one clamped copy on `DxPatch`, renewed at note-on and when the patch changes, and
    the clamp is inline over the raw bytes.
- **The Argon step against the hand kernel.** Stepped one four-lane chain at a time, the Argon step ran 28-37% slower
  than the kernel at n=128: issue-empty cycles rose from 34 to 57 per sample at the same NEON count, each step waiting
  on the last's float latency. Three chains interleaved instruction by instruction (`kChains = 3`,
  `step_chains`), as the kernel computes twelve samples, brought the ops with no input level with it (algorithm
  32 without feedback +7%, inside the images' placement spread). The ops with a bus input stayed 29-36% slower
  (algorithm 1 without feedback: 76.4 against 104.1 at n=128): each group's first instruction adds the bus's fresh
  load, and the kernel issues those loads a block ahead. Loading the next group early in `Mono` made every case 25-30%
  slower: holding the next group's vectors takes the registers the three chains need, and clang spills. So the device
  keeps the kernel for those ops, and the graph spec holds the two bit for bit on ARM.
- **Placement moves these images by up to 8%.** Adding three bench cases to an image, with no change to the DX7 code,
  moved algorithm 32 from 85.0 to 92.4 at n=128. Compare cases within one image where the delta is small.
- **The voice's flags matter.** `dx7::Voice<CongNoise>` is instantiated once in `fixed/dx7/voice.cpp`, built ARM with
  `-finline-functions`. Instantiated in the voice adapter's app file instead, it built Thumb under
  the app's `-fno-inline-functions` of the measurement with fifteen out-of-line `std::array::operator[]` calls among others, and every case ran
  8-16% slower at n=32.
- **The kernel's arithmetic** is `vmla.f32`/`vmul.f32` + `vadd.f32` (no fused multiply-add on the A9's NEON),
  `vcvt.f32.s32 #22` and `#24`, `vcvt.s32.f32 #24`; the Argon step compiles to the same operations with no `vfma`.
  Its interleaved gain ramp is held in order by an empty `asm` with a `"+w"` operand on each intermediate gain: under
  `-funsafe-math-optimizations` clang otherwise folds `(g + d) + d` into `g + 2d`, which the vector spec built with
  that flag caught.
- **The controls move by 0.0-1.4%**, the bound on placement noise between the two images.

## Amp model

`deluge.dsp.fixed.amp_model` runs Neural Amp Modeler's A2 network in 16-bit fixed point, in its two sizes: lite (3
channels) and full (8). Nothing calls it yet. Its layers are assembly (`fixed/amp_model/lite_kernel.s`,
`full_kernel.s`) that keeps every running sum in registers, so its cost is loads, multiplies and, above all, where its
memory is.

Measured on 2026-12-24 with a standalone benchmark on the device, nothing else running: the same layer and filter code
under an earlier C++ wrapper, not this module in the firmware. Cycles per sample over 96 blocks of 128, history slack
1,024, and the share of the CPU at 44.1 kHz. "Flushed" empties L1 and L2 before each block, as a busy song nearly does;
"warm" leaves them alone.

| in SDRAM | lite, warm | lite, flushed | full, warm | full, flushed |
|---|---:|---:|---:|---:|
| nothing | 1,044 (12%) | 1,063 (12%) | 5,164 (58%) | 5,164 (58%) |
| history | 1,661 (19%) | 2,793 (32%) | 8,323 (94%) | 9,078 (103%) |
| history, weights | 1,771 (20%) | 3,003 (34%) | 9,462 (107%) | 10,303 (117%) |
| history, weights, code | 1,774 (20%) | 3,746 (42%) | 9,470 (107%) | 11,190 (127%) |

- **The history's place decides the cost.** Full does not run in real time with its history in SDRAM.
- **The least slack is not the fastest.** At slack 256, lite with everything in SDRAM takes 1,455 cycles warm but 4,042
  flushed; on-chip it takes 1,153.
- **A longer prefetch is slower** at every placement tried: 128 and 256 bytes ahead against lite's 64, 256 and 384
  against full's 128.

What a network needs, in bytes (`history_words`, `weight_words`; the past inputs alone are 38,076 and 101,536):

| | history, slack 128 | 256 | 512 | 1,024 | weights | kernel code |
|---|---:|---:|---:|---:|---:|---:|
| lite | 76,992 | 95,424 | 132,288 | 206,016 | 4,832 | 22,340 |
| full | 200,192 | 249,344 | 347,648 | 544,256 | 26,112 | 32,272 |

## Live pitch shifter

The `pitch_shift` list (`DELUGE_DSP_BENCH_CASES=pitch_shift`) times the read head's resampled read
(`ReadHead::read_resampled`, at a rate of 1.5 over 32-bit frames; `SampleLowLevelReader::readSamplesResampled` until
2026-11-23) and one voice's live pitch shifter
(up 7, down 12, stereo up 7, and up 7 on the harness's percussive signal), each block ingesting the input as the first
voice on its channel does. Medians of three interleaved rounds against the legacy shifter and reader, cycles per
sample (2026-11-05):

| case | n=32 | n=64 | n=128 |
|---|---:|---:|---:|
| sample_read_sinc_mono | −2.7% | +1.4%¹ | −2.6% |
| sample_read_sinc_stereo | −1.8% | −1.8% | −1.9% |
| sample_read_linear_mono | +4.7%¹ | −6.3% | −14.3%¹ |
| sample_read_linear_stereo | −6.4% | −7.5% | −7.9% |
| pitch_shift_up7 | −1.8% | −0.6% | −1.3% |
| pitch_shift_down12 | +0.2% | +0.1% | −0.5% |
| pitch_shift_stereo_up7 | −0.3% | −0.9% | −0.8% |
| pitch_shift_perc_up7 | +0.5% | −1.3% | −1.3% |

¹ Within that case's run-to-run spread (up to 9 cps for linear mono). The delay-chain control cases are level
throughout.

- The reader's gain is the Interpolator's head and tail feeds: its resampled loop allocates differently and stores
  fewer taps.
- The shifter first measured +5% to +21%, worst at small blocks. About 850 cycles a block were the ingest's two scratch
  blocks, value-initialised every block; the rest was the ingest's separate passes (ring walk, fold, follower, ring
  store). The ingest now reads each codec frame once and stores, folds, follows and measures it in one loop, the
  follower stepped through `kernel_ops::step_at`, and the shifter is level with the legacy.
- Copying the play head's state per segment instead of stepping it in place (`kStateInPlace = false`) is slower (+7%
  to +24%): the head's interpolator window is 64 bytes.

The read head (`ReadHead`, src/dsp/fixed/sample_read/read_head.cppm) replaced the reader on 2026-11-23. One run each on
the rig, against the reader, cycles per sample:

| case | n=32 | n=64 | n=128 |
|---|---:|---:|---:|
| sample_read_sinc_mono | −10.4% | −7.6% | −11.1% |
| sample_read_sinc_stereo | −1.6% | −1.2% | −0.9% |
| sample_read_linear_mono | −14.2% | −15.2% | −15.8% |
| sample_read_linear_stereo | −5.1% | −5.5% | −5.7% |

- Its first form was up to 2.2 times slower (linear mono +116%, sinc stereo +14%). Four things closed it, each bit-exact:
  the cursor, phase, amplitude and output pointer held in locals for the read (in the head's state and the output
  struct the compiler reloaded them after every output store, which it could not prove did not alias them); the
  per-frame loop compiled per channel layout; the frames stepped taken from the phase rather than counted or divided
  for (the A9 has no divide instruction); and each 16-bit tap loaded as one halfword. Under `-mno-unaligned-access` a
  two-byte `memcpy` from a `std::byte*` compiles to two byte loads and an `orr`; `__builtin_assume_aligned(p, 2)`
  gives one `ldrsh`, the legacy cast's load.
- One run per source per call, not one per tap, gained nothing alone: the cost was the reloads.
- The sinc read is templated on the source's channels only; its 16-tap filter dwarfs a per-frame test of the output's
  (stereo −4% when templated on both, −1% this way, for about 1.9 KB less code).

## Float kernels across lanes

The `float_filters` list (`DELUGE_DSP_BENCH_CASES=float_filters`) times the float kernels in `Mono`, `Poly` (2 and 4
independent streams, one per NEON lane), `Linked` (2 lanes through one configuration) and an SVF `Bank` (one input into
four band-pass copies, summed). Every case runs under flush-to-zero, as the float instrument will, in the device's build
of the time (`-funsafe-math-optimizations`, which the firmware has since dropped), over 128-sample blocks of seeded
noise scaled to ±1. The smoother is configured again every block (the target alternates ±0.5), inside the timed region.
Medians of three runs of one image on the rig (2026-11-08), n = 128, cycles per channel-sample; the bank is per input
sample, and does four filters' work on each. At n = 128 the three runs agree exactly on every case.

| case | cycles per channel-sample | Poly over Mono |
|---|---:|---:|
| fp_one_pole_mono | 19.03 | |
| fp_one_pole_poly2 | 12.47 | 1.53x |
| fp_one_pole_poly4 | 8.38 | 2.27x |
| fp_one_pole_linked2 | 11.06 | 1.72x (Linked) |
| fp_smoother_mono | 15.18 | |
| fp_smoother_poly4 | 9.01 | 1.68x |
| fp_svf_mono | 26.17 | |
| fp_svf_poly2 | 16.50 | 1.59x |
| fp_svf_poly4 | 12.49 | 2.10x |
| fp_svf_linked2 | 15.65 | 1.67x (Linked) |
| fp_svf_bank4_sum (per input sample) | 34.02 | 3.08x (four Monos) |

Controls: `calibration_loop` 32.03, `delay_feedback_chain_analog` 165.89, `delay_feedback_chain_digital` 12.41.

Poly at four lanes runs the one-pole 2.27x and the SVF 2.10x faster than Mono per channel-sample, and at two lanes
1.53x and 1.59x. The smoother gains 1.68x at four lanes, where Poly also pays four configures per block inside the
timed region. Linked at two lanes, whose frames are interleaved in memory and need no transpose, is a little cheaper
than Poly at two lanes on the one-pole (11.06 against 12.47) and the SVF (15.65 against 16.50). The four-band bank
costs 1.3 Mono SVFs per input sample, 3.08x less than four Monos.

What Poly and Bank pay for, read from the image's disassembly: Poly's loop tests each lane's parked bit before its
load and its store (a mask held in a register or a stack slot, a branch per lane per N frames), and the transpose's
half-swaps are two `vext.64` each; the SVF at four lanes spills a few q registers to the stack. Bank steps four samples,
transposes their four packs and adds them as packs, one `vst1.32` per four samples; its tail mixes a sample at a time.
The arithmetic is the source's, in the source's order: the Bank and Poly SVF loops compute
`v1 = a1·ic1 + a2·v3`, `v2 = ic2 + a2·ic1 + a3·v3` and `(v1 + v1) − ic1` as written.

At n = 128 the controls sit above the earlier tables in this file (analog chain 162.86 to 165.89, +1.9%; digital
11.35 to 12.41, +9%): the whole list runs under flush-to-zero and in a different image layout, and the controls bound
how much the image moved the rest, so read the float figures with that margin.

## The classic voice's envelope

`synth::Envelope` renders once a block for each envelope a voice uses, in integers (`dsp/fixed/envelope/`). The
`mod_matrix` list times it per stage, an AHD's hold, an AR's slew, and 64 decaying envelopes, sixteen voices' worth.
Beside it, the oracle of `tests/unit/dsp/envelope_q31_oracle.h`, which reads the decay tables, through the same case (the
rig, 2026-11-25). Cycles a render over blocks of 32, 64 and 128 samples:

| case | the envelope | the table envelope |
|---|---:|---:|
| envelope_attack | 145 | 72 to 74 |
| envelope_decay | 155 to 170 | 87 to 88 |
| envelope_sustain | 84 to 94 | 43 to 44 |
| envelope_release | 147 to 155 | 63 to 65 |
| envelope_hold | 114 to 115 | |
| envelope_slew | 209 | |
| envelope_decay_x64 | 8,989 to 9,006 | 4,586 to 4,588 |

A stage is a 23-bit position and a curve: an exponential by polynomial, for any curve, where the tables hold two. Both
hold 32 bytes. The slew's level keeps 31 bits below its last, two 64-bit multiplies, so that one a minute long is right
in blocks of one sample. The same shapes with a float level measured 244 to 279 cycles in a moving stage.

## Float voice slice

The `float_voice` list (`DELUGE_DSP_BENCH_CASES=float_voice`) times the float oscillators (`fp::BlepOscillator` and
`fp::TableOscillator`, both sawtooth), `fp::Envelope`, and a whole voice, `Chain<oscillator, fp::Svf,
fp::Vca<fp::Envelope>>`, in `Mono`, `Poly` (2 and 4 independent voices, one per NEON lane) and `Linked` (2 lanes through
one configuration). Every case is a generator, run under flush-to-zero in the device's build of the time
(`-funsafe-math-optimizations`, since dropped). Lane l's pitch is 0.0041 + 0.0137·l of the sample rate, and the voice's
SVF is a low-pass at cutoff 0.03 + 0.05·l, Q 0.8 + l. The envelope and voice cases come in two regimes. The **moving**
cases are gated: lane l gets a gate-on once in 8 blocks and a gate-off 4 blocks later, 2·l blocks behind lane 0, and the
lane programs differ (ADSR, four-segment, ASR), so the lanes sit in different stages; their stages last 25 to about
1,070 samples, and the gate events are inside the timed region. The **sustain** cases gate every lane on once at setup,
render 8192 samples, and time blocks with no gate event and no stage change. The **fade** case starts a fade of 128
samples in every lane as the last one ends. One run of one image on the rig (2026-11-25), cycles per channel-sample:

| case | n = 32 | n = 64 | n = 128 | Poly over Mono (128) |
|---|---:|---:|---:|---:|
| fp_blep_saw_mono | 52.51 | 52.25 | 52.12 | |
| fp_blep_saw_poly2 | 25.18 | 24.71 | 24.48 | 2.13x |
| fp_blep_saw_poly4 | 20.31 | 19.85 | 19.58 | 2.66x |
| fp_table_saw_mono | 48.46 | 48.22 | 48.11 | |
| fp_table_saw_poly2 | 37.51 | 37.07 | 36.90 | 1.30x |
| fp_table_saw_poly4 | 31.82 | 30.82 | 30.51 | 1.58x |
| fp_envelope_mono | 30.98 | 21.10 | 16.65 | |
| fp_envelope_poly4 | 34.33 | 19.73 | 12.58 | 1.32x |
| fp_envelope_sustain_poly4 | 13.44 | 9.14 | 6.98 | |
| fp_envelope_fade_poly4 | 48.63 | 47.81 | 47.27 | |
| fp_voice_blep_mono | 100.41 | 87.78 | 82.13 | |
| fp_voice_blep_poly2 | 71.06 | 52.78 | 43.93 | 1.87x |
| fp_voice_blep_poly4 | 70.17 | 54.60 | 46.78 | 1.76x |
| fp_voice_blep_linked2 | 88.43 | 76.76 | 71.57 | 1.15x (Linked) |
| fp_voice_blep_sustain_mono | 89.67 | 82.34 | 78.74 | |
| fp_voice_blep_sustain_poly4 | 48.21 | 43.29 | 40.84 | 1.93x |
| fp_voice_table_poly4 | 79.01 | 63.07 | 55.57 | |

Controls: `calibration_loop` 32.03, `delay_feedback_chain_analog` 165.88, `delay_feedback_chain_digital` 12.36.

**Envelope.** Its step is the run's map, `b += c; v = b + v·a`: a four-lane loop takes four frames in 32 instructions,
12 of them vector arithmetic, loop control and the transpose's included, and nothing in it tests for a stage's end.
What a run costs (`run_length`, then `prepare_run` across the lanes) is per run, so the figures depend on the block
size: fitting cost = c + K/n to n = 32 and 128 gives K of about 930 cycles per lane per block moving and 280 held. An
envelope that tested each sample for its stage's end (a threshold compare, a lane reduction and a branch) measured,
through the same cases and lanes, 26.54 Mono, 27.24 moving and 23.41 held at n = 128; 33.52, 42.69 and 29.35 at n = 32.
A fade is drawn in pieces of a sixteenth of it, 8 samples of these 128, so each is a run: it costs 48 cycles whatever
the block.

**Oscillators.** The BLEP saw gains the most from Poly, 2.14x at two lanes and 2.67x at four: its step is arithmetic
only and its per-lane compare-and-select runs across the lanes. The table saw gains 1.30x and 1.58x; an earlier image
of the same code read 1.52x, so read the table cases to a few percent.

**Whole voice.** The filters' 2.1 to 2.3x carries to a voice in part: at four lanes the held BLEP voice runs 1.93x
faster than its Mono and the moving voice 1.76x; at two lanes the moving voice gains 1.87x. The held voice at four
lanes, 40.84 at n = 128, is 5% above the sum of its parts at four lanes (oscillator 19.58, SVF 12.49 from the filters'
list, held envelope 6.98: 39.05). The moving voice, 46.78, is 5% above its parts' 44.65. Why is not established.
`Linked` at two lanes, which steps each lane's scalar chain one after the other, is 1.15x its Mono.

**Table against BLEP.** In Mono the table saw is 8% cheaper than the BLEP saw (48.11 against 52.12). Under Poly at four
lanes it is 56% dearer (30.51 against 19.58), and a moving table voice at four lanes costs 55.57 against 46.78 for the
BLEP voice, 19% more. The table's read is a gather: each lane loads its own two neighbouring samples from its own band,
and a NEON register cannot do that in one instruction. The four bands (8 KB each in the 90 KB set, in SDRAM) also share
the 32 KB data cache with the voice's own state.

**Placement and build.** The saw-band set is 90,156 bytes of storage written once by `build_saw_bands()`. In the
device's on-chip SRAM the `float_voice` image does not link (its SRAM image would overrun `.rtt_cached_reserve`); the
storage is `PLACE_SDRAM_BSS`, in SDRAM, where it is all-zero at boot as the section requires. With it there the image's
SRAM heap starts at 0x20283fe0 against 0x20276590 for the `float_filters` image from the same tree (56 KB more for the
list), 422 KB of heap left. The one build takes 71.7 million cycles on the device with cold caches, about 0.18 s at the
A9's 400 MHz, and belongs off the audio tier at boot.

### Ladder and drift

The same list times `fp::Ladder` alone, as a processor over the filters' noise input (`fp_ladder_{clean,drive}_{mono,
poly4}`: lane l on LP24, LP12, HP and BP in turn, cutoff 0.02 + 0.03·l, resonance 2, drive 2, compensated), and the
ladder voice `Chain<fp::BlepOscillator, fp::Ladder, fp::Vca<fp::Envelope>>` (`fp_voice_ladder_{mono,poly4}`: the BLEP
voice's saws, programs, gains and gate schedule through a CLEAN LP24 ladder at cutoff 0.03 + 0.05·l, resonance 2). In
the voice cases every lane has its own `fp::Drift` (time 32 blocks), stepped once per block and applied as a voice's
owner would, the pitch by up to 3 cents and the cutoff by up to 5%: each lane's whole chain is configured again at the
start of every block, inside the timed region. One run of one image on the rig (2026-11-25), cycles per channel-sample:

| case | n = 32 | n = 64 | n = 128 | Poly over Mono (128) |
|---|---:|---:|---:|---:|
| fp_ladder_clean_mono | 181.45 | 180.71 | 180.35 | |
| fp_ladder_clean_poly4 | 72.99 | 71.74 | 71.12 | 2.54x |
| fp_ladder_drive_mono | 695.81 | 694.96 | 694.80 | |
| fp_ladder_drive_poly4 | 297.35 | 296.17 | 295.60 | 2.35x |
| fp_voice_ladder_mono | 328.19 | 279.16 | 255.39 | |
| fp_voice_ladder_poly4 | 207.95 | 150.63 | 122.20 | 2.09x |
| fp_voice_blep_mono (SVF, no drift) | 100.41 | 87.78 | 82.13 | |
| fp_voice_blep_poly4 (SVF, no drift) | 70.17 | 54.60 | 46.78 | 1.76x |

**The ladder.** CLEAN costs 180.35 in Mono and 71.12 at four lanes, 5.7 times the SVF's 12.49 at four lanes (filters'
list). Its step is one dependent chain (the feedback sum, the resolved input, the saturator, four stages in series), so
Mono spends more cycles waiting than issuing: 72.3 instructions and 108.2 issue-empty cycles per sample. Four lanes
hide part of that, 2.54x. DRIVE runs the four stages twice and saturates every stage's input, eight saturators (four in
each of two passes) against one: 3.85 times CLEAN in Mono (694.80) and 4.16 times at four lanes (295.60), above the 2
to 3 times the design estimated. At four lanes one DRIVE voice is about 13 million cycles a second at 44.1 kHz, 3.3% of
the A9's 400 MHz; one CLEAN voice is 0.8%.

**The ladder voice.** At four lanes and n = 128 the drifting ladder voice costs 122.20, 2.61 times the SVF voice
(46.78); in Mono 255.39, 3.11 times. Its parts at four lanes (BLEP saw 19.58, CLEAN ladder 71.12, moving envelope
12.58) sum to 103.28, 18.9 below the voice. Fitting cost = c + K/n to n = 32 and 128 gives K of about 3,660 cycles per
lane per block at four lanes (3,110 in Mono), against about 1,000 (780) for the SVF voice, which is gated on the same
schedule but configured once. The difference, about 2,700 cycles per lane per block (2,300 in Mono), is the inferred
cost of reconfiguring the whole chain every block (the coefficients in double: the oscillator's increment and the
ladder's tan_pi and loop terms; and the envelope's program, checked as it is set), not a separate measurement. At n =
128 that is about 21 cycles per channel-sample, 17% of the voice.

**Aliasing (host).** A measure in `fp_ladder_spec` (`aliasing`) drives an additive saw, alias-free, through the
ladder and reports the energy more than 8 bins from every harmonic over the fundamental's, under a four-term
Blackman-Harris window over 65,536 samples (the saw alone reads −96 dB). Into LP24 at cutoff 0.2: at f0 = 0.0213
(about 1 kHz), CLEAN at resonance 0 −42.7 dB, CLEAN at resonance 3.5 −25.9 dB, DRIVE at resonance 3.5 and drive 8
−27.1 dB; at f0 = 0.005 (about 240 Hz) all three are at −91 to −93 dB. The saturators fold their harmonics back into
the band on high notes in both flavours, CLEAN's at resonance as much as DRIVE's; at resonance 3.5 the figure may also
include any non-periodic response of the loop, which the measure does not separate. The PolyBLEP saw itself, by the
same measure, reads −29.8 dB at f0 = 0.0213 and −66.8 dB at 0.005, so a BLEP voice's high notes carry the oscillator's aliasing as well as
the ladder's.

## Float warp oscillator

The `float_warp` list (`DELUGE_DSP_BENCH_CASES=float_warp`) times `fp::warp::Osc` (one oscillator with two warp
slots, `src/dsp/fp/warp/warp_osc.cppm`) over four voices, one per NEON lane, against today's `fp::TableOscillator`
saw. Lane l plays 110 Hz · 1.5^l; the slots run at depth 0.6; the modulator is a fixed triangle at twice lane 0's pitch
and a hard sync's master a phasor at lane 0's pitch, both filled at setup. The 2x cases include the half-band
decimator (`fp::HalfbandDecimator`, 47 taps) that brings them back to the output rate. Three runs of one image on the
rig (2026-11-28, the decimator reading its windows in place over three partial sums), mean ± sd, cycles per
voice-sample at the output rate:

| case | n = 32 | n = 64 | n = 128 | over the dry 2x path (128) |
|---|---:|---:|---:|---:|
| fp_table_saw_poly4 (reference) | 32.43 ± 0.21 | 31.71 ± 0.04 | 31.51 ± 0.03 | |
| fp_warp_dry_x1_poly4 | 29.83 ± 0.19 | 30.43 ± 0.12 | 32.02 ± 0.06 | |
| fp_warp_dry_x2_poly4 | 124.45 ± 0.14 | 122.08 ± 0.05 | 126.41 ± 0.21 | |
| fp_warp_pm_poly4 | 163.46 ± 0.05 | 162.22 ± 0.12 | 161.72 ± 0.09 | +35.3 |
| fp_warp_pm_feedback_poly4 | 164.29 ± 0.11 | 161.62 ± 0.09 | 169.37 ± 0.11 | +43.0 |
| fp_warp_fm_linear_poly4 | 154.89 ± 0.07 | 147.73 ± 0.17 | 143.65 ± 0.07 | +17.2 |
| fp_warp_sync_hard_poly4 | 126.33 ± 0.02 | 122.77 ± 0.10 | 127.02 ± 0.06 | +0.6 |
| fp_warp_squeeze_poly4 | 158.16 ± 0.14 | 153.82 ± 0.04 | 158.21 ± 0.15 | +31.8 |
| fp_warp_harmonic_poly4 | 167.45 ± 0.06 | 169.01 ± 0.15 | 173.60 ± 0.15 | +47.2 |
| fp_warp_fold_poly4 | 172.73 ± 0.15 | 170.83 ± 0.22 | 177.70 ± 0.13 | +51.3 |
| fp_warp_two_slots_poly4 (PM, squeeze) | 186.45 ± 0.27 | 182.28 ± 0.17 | 184.29 ± 0.18 | +57.9 |
| fp_warp_pm_mono | 286.51 ± 0.06 | 275.38 ± 0.02 | 269.69 ± 0.02 | |
| fp_halfband_poly4 | 62.88 ± 0.01 | 55.50 ± 0.00 | 51.88 ± 0.00 | |

- **The 1x path costs what the table saw costs** (32.0 against 31.5): the `u32` phase and the band read are no dearer
  than the float phase.
- **The 2x path is about 4x the 1x path, and the decimator is 40 % of it.** The oscillator at twice the rate is about
  74 cycles, the decimator 51.9 at n = 128 (62.9 at n = 32, where the history copy once per block weighs more). Its
  first form (a ring history written twice per input, one serial multiply-add chain) took 65.3, with 41 instructions
  and 31 issue-empty cycles per voice-sample; reading the windows in place over three partial sums brought that to 30
  instructions and 26 issue-empty, and the whole 2x path from 138.3 to 126.4 (PM on one voice from 357.4 to 269.7).
  About 19 NEON operations per voice-sample would issue in about 30 cycles at the A9's half-width float rate, so it
  still waits on its loads; an allpass half-band (about a third of the multiplies) is the next thing to try.
- **A warp adds 1 to 51 cycles.** Sync is almost free (a compare and a select in the phasor pass). Linear FM, PM and
  squeeze cost one pass each (17 to 35). Harmonic and fold are the dearest (47 and 51: a u32 multiply at half rate, and
  a convert-and-back). Two slots cost less than their sum (58 against 67): the passes share loads.
- **The fused feedback loop costs 8 cycles more than PM's passes** (169.4 against 161.7), so fusing the stage's passes
  generally is not where the time is; the decimator and the passes' stores are.
- **Four voices in lanes are 1.67x one voice** (PM: 269.7 against 161.7); the one-voice case gained most from the
  decimator rework, which had been a larger share of its time.
- **Against the float voice slice** (held Poly4 voice, `fp_voice_blep_sustain_poly4`, 40.84): one warped oscillator at
  2x with one warp is about 4x a whole held voice today. The engine decimates once per voice after the mix, so a voice
  of two warped oscillators is about 2 × 110 + 52 ≈ 272 cycles per sample before its filter and envelope, about 3 % of
  the A9's cycles per voice at 44.1 kHz and 400 MHz.
- The 2x warp cases carry L1 refills (0.5 to 1 per sample at n = 128): the band tables live in SDRAM
  and the gathers miss more over a longer block.
- `BENCH-INFO`: `build_saw_bands_cycles` 71,696,461 and `build_tri_bands_cycles` 39,297,114 (about 0.18 s and 0.10 s),
  caches cold, once at boot.

### SUPER: seven copies of the phasor

`Mode::SUPER` (`src/dsp/fp/warp/warp_osc.cppm`) turns the oscillator's phasor into up to seven detuned copies, each
read through the oscillator's shape and summed at Szabo's normalised gains; the other slot's warp acts on every copy,
an output warp once on the sum. Six `float_warp` cases, three runs of one image on the rig (2026-11-30), cycles per
voice-sample at n = 128, mean ± sd:

| case | cycles | against |
|---|---:|---|
| fp_warp_super_x1_poly4 (saw, 7 copies, 1×) | 228.95 ± 0.01 | fp_warp_dry_x1_poly4 26.98: 32.7 per copy |
| fp_warp_super_count3_x1_poly4 | 98.12 ± 0.01 | 32.7 per copy |
| fp_warp_super_pulse_x1_poly4 | 326.91 ± 0.01 | 1.43× the saw (two reads per copy) |
| fp_warp_super_x1_mono | 385.1 (two runs; the third 474.6, with 12 % more instructions) | Poly4 1.68× as fast per voice |
| fp_warp_super_pm_poly4 (2×) | 666.28 ± 0.03 | fp_warp_pm_poly4 93.93: 7.1× |
| fp_warp_super_fold_poly4 (2×) | 516.94 ± 0.06 | fp_warp_fold_poly4 113.71: 4.5× |

- **A copy costs about 33 cycles**, a little over one plain oscillator at 1× (27): its own phasor pass, its read, and
  the add at its gain. The cost is linear in the count.
- **Beside a warp at 2×** a copy costs its phasor and read at twice the rate plus the warp's pass, so PM (a read warp,
  per copy) costs 7.1× PM alone, and fold (an output warp, once on the sum) 4.5×. The spec's estimates (180–200 alone,
  550–650 beside a read warp, 420–450 beside an output warp) were low by 15 to 25 %.
- **The block carries three values, not fourteen.** The first build kept each copy's increment and gain in
  `OscBlockT`, and the pool moved them every block for every warp voice, SUPER on or not: the Poly4 warp voice went
  from 262.09 to 279.64 cycles per voice-sample (`fp_pool_warp_4`, data-cache stalls 2.3 → 14.6), dire 153.33 →
  166.57. The block now carries the detune and the centre and side gains, and the render works out each copy's
  increment once per block as linear FM works out an increment; the voice measures 259.95 (dire 151.15, Mono bank
  669.51 against 685.90). The state still carries twelve phasors (the side copies and their dry phasors).
- The plain oscillator cases moved with the render's new branch: dry 2× 65.71 (68.55 before), PM 93.93 (96.44),
  sync 80.23, while the scalar PM case rose to 286.51 (274.18); the pool's Mono bank, the scalar path that matters,
  fell.

## Float voice pool

`float_pool` list (`docs/dev/device_benchmarking.md`): the float voice slice's BLEP voice (BLEP saw → LP SVF → envelope
amplifier) as pool stages through `audio::pool::VoicePool`, every part held in sustain on one program, the pool writing
every part's block values (an increment's reciprocal, the SVF's tan) inside the timed region. Cycles per voice-sample
(the churn case per pool-sample), mean ± sd over three runs, 2026-11-29.

| case | n = 32 | n = 64 | n = 128 |
|---|---|---|---|
| fp_voice_blep_sustain_mono | 91.16 ± 0.17 | 83.03 ± 0.00 | 79.02 ± 0.00 |
| fp_voice_blep_sustain_poly4 | 53.24 ± 0.01 | 46.93 ± 0.01 | 43.78 ± 0.01 |
| fp_pool_blep_1 | 150.52 ± 0.09 | 127.19 ± 0.03 | 115.58 ± 0.04 |
| fp_pool_blep_2 | 114.16 ± 0.11 | 91.39 ± 0.04 | 79.95 ± 0.06 |
| fp_pool_blep_3 | 97.46 ± 0.07 | 74.24 ± 0.06 | 62.62 ± 0.06 |
| fp_pool_blep_4 | 81.21 ± 0.05 | 59.73 ± 0.05 | 49.00 ± 0.03 |
| fp_pool_blep_5 | 93.38 ± 0.06 | 72.40 ± 0.05 | 61.89 ± 0.02 |
| fp_pool_blep_8 | 79.88 ± 0.03 | 59.06 ± 0.02 | 48.66 ± 0.02 |
| fp_pool_blep_churn (per pool-sample) | 627.16 ± 0.28 | 391.92 ± 0.27 | 272.30 ± 0.13 |

- **Against the slice's held voice.** Poly4: 49.00 against 43.78 (+12 %). Mono: 115.58 against 79.02 (+46 %). The
  pool's overhead fits a + b/n across the three sizes: b ≈ 970 cycles per part per block in both (the per-block
  configure, mostly the SVF's tan), and a ≈ +29 cycles per sample in a Mono bank but ≈ −2.4 per voice-sample in a
  Poly4 bank. Stage-major over packed buffers skips the transposes `Poly` does per frame; over one f32 lane it loses
  the fused chain's registers (each stage stores and reloads the block). The slice's cases give each lane its own
  program; the pool's share one.
- **The bank table** (`audio::pool::kBlepVoiceCosts`, n = 128): Mono 115.58, Poly2 2 × 79.95 = 159.90, Poly4
  4 × 49.00 = 196.00 cycles per sample. A Poly4 bank holding three parts costs 3 × 62.62 = 187.86: the parked lane
  saves only its configure (≈ 970 / 128).
- **Additivity.** 5 parts: 5 × 61.89 = 309.45 against Poly4 + Mono = 311.58 (−0.7 %); 8 parts: 8 × 48.66 = 389.28
  against 2 × Poly4 = 392.00 (−0.7 %). A sound's cost is the sum of its banks'.
- **Churn.** Per three blocks the extra cycles are 3n · churn − n · (2 · 3 · fp_pool_blep_3 + 2 · fp_pool_blep_2):
  34,190 at n = 32, 36,000 at n = 128, so a constant per event: about 9,000 cycles per lane moved, an upper bound that
  also carries a part's start, its cull and its retire (four moves per cycle). At n = 128 a shape change every block
  would add about a third to the pool's cost.
- **The census workload** (reading A, shares of sounding time at 1 to 8 parts: 73.7, 6.7, 11.4, 3.4, 1.5, 0.3 and
  3.0 %): the adaptive banks cost 142.4 cycles per sample on average against 205.4 for Poly4 banks only, 31 % less.
  The single voice dominates: a Mono bank nearer the slice's Mono voice would cut it further.
- **Packing bound** (`voice_pool_chain_spec`): a pooled part's output is within 2^-18 of its solo render; measured
  worst 0x1.2p-21 on x86 and on the A9 under qemu. Without the envelope, and for a part alone in a Mono bank, it is
  bit for bit.

### The fused bank render

A bank renders its leading block-only stages a whole block each, then its steppable stages fused, one sample at a
time through every stage (`audio::pool::steppable_stage`; each stage keeps its own runs). The BLEP voice is all
steppable; the warp voice's `WarpStage` is block-only, its SVF and amplifier fused after it. `render_into` adds each
bank's lanes into the stereo mix inside that loop. Cycles per voice-sample at n = 128, medians of three rounds on the
rig alternating the image before (`3d09e67a0`) and after, each round's spread within ±0.6 (2026-12-02):

| case | stage by stage | fused | change |
|---|---|---|---|
| fp_voice_blep_sustain_mono (`dsp::Chain`) | 79.70 | 79.62 | — |
| fp_pool_blep_1 | 113.51 | 89.06 | −21.5 % |
| fp_pool_blep_2 | 86.00 | 52.63 | −38.8 % |
| fp_pool_blep_3 | 65.92 | 61.64 | −6.5 % |
| fp_pool_blep_4 | 51.68 | 48.36 | −6.4 % |
| fp_pool_blep_5 | 63.52 | 55.76 | −12.2 % |
| fp_pool_blep_8 | 51.28 | 47.88 | −6.6 % |
| fp_pool_blep_churn (per pool-sample) | 290.15 | 276.72 | −4.6 % |
| fp_pool_warp_1 | 633.66 | 602.76 | −4.9 % |
| fp_pool_warp_2 | 420.05 | 397.91 | −5.3 % |
| fp_pool_warp_4 | 264.82 | 254.60 | −3.9 % |
| fp_pool_warp_dire_4 | 157.63 | 146.20 | −7.3 % |

The narrow banks gain most: a Mono bank's lone lane and a Poly2 bank's two no longer store and reload each stage's
block. A lone BLEP part is now 12 % over the fused chain (89.06 against 79.62), from 42 %; the rest is the pool's
per-block configure (≈ 970 cycles per part) and the sink's store. Stepping from local copies of the bank's block and
coefficient values (so the sink's stores cannot alias them) changed a Mono bank by +0.2 % and cost the Poly4 banks up
to +4.4 %: not kept. The SUPER and wavetable warp cases gain 0.4 to 4.9 % (their oscillators dominate). The bank
tables (`kBlepVoiceCosts`, `kWarpVoiceCosts` and the SUPER and wavetable tables) are these figures times each bank's
lanes.

### Note offsets

A note started at sample k of a block runs ahead after the banks, alone in a scratch Mono bank over samples k..n, and
joins a bank at the next edge; a release or choke on its sample is the envelope's scheduled gate (a countdown that ends
a run). `fp_pool_warp_entry_{1,2}` start 1 or 2 warp notes at sample 37 of every block while the last block's fade out
in their bank. Medians of three rounds alternating with F2a's image (`f6094bb48`), n = 128, 2026-12-02:

| case | cycles per voice-sample | against |
|---|---|---|
| fp_pool_warp_entry_1 | 1238.72 | fp_pool_warp_1 608.07 |
| fp_pool_warp_entry_2 | 1045.14 | fp_pool_warp_2 399.56 |

A start costs about 80,700 cycles a note (one note) and 82,600 (two): about 55,000 of it is the note's own 91 samples,
rendered alone, and about 25,000 the rest of starting it (its lane started, its controls, a Mono bank's configure, its
placement at the next edge and its retire), about 2 % of a block's cycles at 44.1 kHz. A start at sample 0 takes the old
path. The plain cases moved −0.4 % to +1.1 % (the lone warp voice +1.1 % in every round: the edge's extra checks or the
image's layout).

### Fades, fade slots and the Shared crossfade (F2c)

The pool fades a stolen, culled or choked part by its lane's linear gain ramp, applied in the sink only for a bank with
a lane ramping; it holds its polyphony plus four fading parts; an edit to `Shared` crosses held parts over in one
block (a copy of each crossing bank rendered under the old `Shared`, then the bank under the new one). Medians of
three rounds alternating with F2b's image (`74b7121d9`), n = 128, 2026-12-02:

| case | F2b | F2c | |
|---|---|---|---|
| fp_pool_blep_1 | 91.26 | 92.13 | +1.0 % |
| fp_pool_blep_2 | 54.09 | 54.34 | +0.5 % |
| fp_pool_blep_3 | 63.09 | 51.15 | −18.9 % |
| fp_pool_blep_4 | 49.43 | 40.45 | −18.2 % |
| fp_pool_blep_8 | 48.64 | 39.63 | −18.5 % |
| fp_pool_blep_churn | 288.00 | 271.29 | −5.8 % |
| fp_pool_warp_1 | 607.89 | 608.03 | 0.0 % |
| fp_pool_warp_2 | 399.40 | 399.48 | 0.0 % |
| fp_pool_warp_4 | 256.23 | 263.51 | +2.8 % |
| fp_pool_warp_entry_1 | 1221.35 | 1178.83 | −3.5 % |
| fp_instrument_warp_4 (CLAP) | 281.10 | 284.81 | +1.3 % |

- **The bank render is inlined once per width.** The crossfade's old render is a second call of it; out of line, the
  fused loop ran 17 to 23 more instructions a sample (Mono +22 %, Poly2 +40 %), so the hot render is forced inline
  and the old render is a function of its own. Inlined per width, the BLEP Poly4 bank runs 18 % faster than before.
- **The warp Poly4 cases' +2 to +4 %** (`fp_pool_warp_4`, `_dire_4`, `_wt_4`) run fewer instructions; the cycles are
  data-cache stalls (`fp_pool_warp_4`: 1,764 → 6,302 a block) from the image's layout, not the pool's code or place.
  In an image of `fp_pool_warp_4` alone, with the pool moved through one cache way in 512-byte steps (a throwaway
  sweep), it measured 253.9 to 256.2 (888 to 1,994 stalls a block) at every offset, at or below F2b's 256.23; the same
  code in the `float_instrument` image measures −4.6 %. Choosing the pool's alignment would buy at most 1 %, and only
  for one image's layout.
- **A crossfade** (`fp_pool_warp_crossfade_{1,4}`: the sound edited every 8th block, PLAIN ↔ PLAIN_NO_FOLD, against
  the mean of the two steady cases, 521.67 and 240.08) costs 1.2 blocks of the steady sound with one part (79,000
  cycles) and 1.5 with four (185,000): the old render, the bank's copy and the restarted stages.
- **Room.** Four fade slots and one crossfade scratch bank (one width at a time, every width sharing it) double a
  four-voice warp pool's storage (22.7 KB → 45.4 KB).

### The float mod matrix (F1b-1)

Each layer evaluates its matrix once a block: a layer pass, then a part pass for each part as the pool asks for its
controls; a part's modulated level and pan are its mix gains, which glide across the block. Medians of three rounds
alternating with F2c's image (`6f3e0f41b`), n = 128, 2026-12-03:

| case | F2c | F1b-1 | |
|---|---|---|---|
| fp_instrument_warp_1 (CLAP) | 660.76 | 672.73 | +1.8 % |
| fp_instrument_direct_4 | 281.04 | 303.22 | +7.9 % |
| fp_instrument_warp_4 (CLAP) | 282.48 | 305.67 | +8.2 % |
| fp_instrument_direct_4_matrix (16 cables) | — | 318.62 | +5.1 % on direct_4 |
| fp_pool_blep_1 | 91.66 | 90.12 | −1.7 % |
| fp_pool_blep_4 | 40.53 | 43.29 | +6.8 % |
| fp_voice_blep_sustain_poly4 | 47.97 | 46.13 | −3.8 % |
| fp_pool_warp_4 | 264.96 | 264.35 | −0.2 % |

- **The matrix's cost** at four voices with only the default cable (velocity onto the parts' gain) is about 19 instructions a
  voice-sample, some 2,400 a part a block: the part pass (its sources, its cabled destinations, the slot's values),
  the row's values remapped, the mix gains read and stepped. Sixteen cables (the four LFOs, the note's sources,
  macros, a depth cable, an LFO on level) add 5 %. Evaluating parts four to a NEON op, the spike's plan, would cut the
  part pass; the per-part pass was kept for its simpler seam (the pool's one controls call per part).
- **Three code-generation traps on the way**, each caught on the rig: the bank render left to the inliner went out of
  line as the render paths grew, and its loop then reloaded its coefficients and spilled its state every sample (BLEP
  Mono +22 %); a sink made outside the render function could not be proven to miss the bank (one render per width and
  sink now, its loop forced inline, a buffer sink made there from the bank); and `copy_stepped`'s `std::apply` stayed out
  of line, taking the loop's state copy by address, so every store in the loop could alias it (expanded by index now:
  the BLEP voice slice 4 % faster, the pool's mix loops a third shorter). The mix glide steps a running gain (one add a
  channel), 0 while the gains hold, so a steady gain stays exact.
- **BLEP Poly4** (+7 %) runs fewer instructions than F2c's; the extra cycles are issue stalls of the loop's schedule.
- **Room.** The `float_instrument` image has about 10 KB of on-chip room left; a second mix loop per width (a gliding
  copy beside the steady one) did not fit.

### The float envelopes (F1b-2)

Against F1b-1 (4b77ab9c4), 3 rounds each, 2026-12-03, cycles per voice-sample at n = 128:

| case | F1b-1 | F1b-2 | |
|---|---|---|---|
| `fp_instrument_direct_4` (a new layer: velocity and ENV 1 onto the gain) | 304.6 | 311.4 | +2.2 % |
| `fp_instrument_direct_4_matrix` (16 cables) | 323.1 | 333.0 | +3.1 % |
| `fp_instrument_direct_4_envelopes` (ENV 2 to 4 cabled, velocity onto ENV 1's attack) | | 345.3 | +10.9 % on direct_4 |
| `fp_instrument_warp_1` (through CLAP) | 671.3 | 688.9 | +2.6 % |
| `fp_instrument_warp_4` (through CLAP) | 305.3 | 315.8 | +3.4 % |
| BLEP pool, 1 to 8 parts | | | +0.5 % at most |

- **The default patch costs 2.2 % more** (311.4; 16 cables 333.0, +3.1 %; through CLAP 315.8, +3.4 %). A host
  profile (`perf stat` on four sustained notes, a variant per suspect) found most of a first 6.8 % was waste: the
  envelope passes zeroing four programs a part a block before asking whether any envelope runs (40 % of the extra
  instructions), the layer's base amp program built and compared every block, and the pool copying the layer's settings
  into each part's `PartSettings` every block. 64 destinations against 48 cost 2 % of it. What is left is the features':
  the SCALE product, velocity squared by its curve, the per-part amp check, the layer pass's 20 envelope params. The
  next lever is the part pass across four parts on NEON.
- **Three block envelopes per part** cost about 34 cycles per voice-sample: a four-lane `EnvBank` step per part per
  block, plus their cables.
- **The BLEP pool** is unchanged: the amp stage has no depth (a depth multiply per sample cost it 4 to 6.5 % at 3 to
  8 parts before it went).

### Lanes are parts (F1c-1)

Against F1b-2 (8f9255ca0), 3 rounds each, 2026-12-03, cycles per voice-sample at n = 128 (instructions):

| case | F1b-2 | F1c-1 | |
|---|---|---|---|
| `fp_instrument_direct_4` | 310.6 (217) | 314.4 (211) | +1.2 % |
| `fp_instrument_direct_4_matrix` | 331.8 (233) | 329.2 (216) | −0.8 % |
| `fp_instrument_direct_4_envelopes` | 343.8 (248) | 345.5 (236) | +0.5 % |
| `fp_instrument_warp_1` | 689.1 (611) | 696.4 (622) | +1.1 % |
| `fp_instrument_warp_4` | 314.6 (218) | 319.4 (211) | +1.5 % |

- **Fewer instructions, no fewer cycles.** The part pass over a bank runs 3–7 % fewer instructions at four voices, and
  the cycles stay within ±1.5 %: the pass still moves each lane between NEON and the core one value at a time (the note's
  sources in, each lane's row values out to the row's scalar controls, the per-lane amp check), and on the A9 each such
  move stalls. The win waits on F1c-2, the row's block coefficients over the bank's lanes, which removes the per-lane
  gather; a part alone (`warp_1`, a Mono bank) gains nothing from lanes and pays the extra bookkeeping.
- **The image.** The instrument's pool keeps a per-part state, so it is a different type from the plain warp pool: the
  float_instrument list no longer carries `fp_pool_warp_*` (two copies of the warp render did not fit).

### The row over lanes (F1c-2)

Against F1c-1 (101814c5b), 3 rounds each, 2026-12-04, cycles per voice-sample at n = 128 (instructions). Both images
built with `DELUGE_DSP_BENCH_SKIP=delay_feedback_chain`: with the row's bank forms (Poly2 and Poly4) the full list
outgrows the on-chip SRAM (F1c-1's image had about 10 KB to spare; the trimmed F1c-2 image has 13.5 KB).

| case | F1c-1 | F1c-2 | |
|---|---|---|---|
| `fp_instrument_direct_4` | 310.8 (211) | 302.2 (204) | −2.7 % |
| `fp_instrument_direct_4_matrix` | 321.5 (217) | 314.2 (210) | −2.3 % |
| `fp_instrument_direct_4_envelopes` | 336.6 (236) | 329.9 (229) | −2.0 % |
| `fp_instrument_warp_1` | 687.7 (622) | 682.7 (615) | −0.7 % |
| `fp_instrument_warp_4` | 317.2 (212) | 306.0 (205) | −3.6 % |

- **A third of the ceiling.** Building the row once per bank with lane 0's values copied to every lane (a throwaway)
  ran 7.5–8.9 % faster; the real bank form builds every lane's own blocks, so the band search, the table fields and
  each lane's pitch (`std::exp2`) stay per lane, and the longer tan and the reciprocals' Newton steps cost their share.
  The rounds agree within 0.1 %. At smaller blocks the control work weighs more: `direct_4` 498.5 → 458.1 at n = 32
  (−8.1 %), 373.8 → 354.8 at n = 64 (−5.1 %).
- **The BLEP pool** (`float_pool`), its SVF gains now float instead of double: 2.2–4.5 % faster (`fp_pool_blep_4`
  43.5 → 41.6). **The modal bank** (`physical`), on the series tan: 0.2–0.6 % slower (`fp_modal_64_poly4`
  1329.3 → 1335.4). **The layered drums**: unchanged.
- **What is left per lane:** the note's sources into the pass, the amp check, the band search and the pitch.

## Float warp voice through the pool

`float_pool_warp` list (`docs/dev/device_benchmarking.md`): the warp voice (`audio::pool::WarpStage`: osc 1 a saw with
FM phase from osc 2 and a fold, osc 2 a triangle, both mixed at 2× and decimated once per part; then the pool's SVF
and envelope amplifier), every part held in sustain, the pool writing every part's block values inside the timed
region. Cycles per voice-sample, mean ± sd over three runs, 2026-11-29, with the mipmapped band tables ("Band table
sizes" below) and the 2× path decimated through the 4-coefficient allpass half-band ("Fewer operations" above); the
47-tap FIR's figures before it in brackets.

| case | n = 32 | n = 64 | n = 128 |
|---|---|---|---|
| fp_pool_warp_1 | 768.24 ± 0.40 (807.76) | 714.24 ± 0.32 (755.38) | 686.13 ± 0.12 (729.46) |
| fp_pool_warp_2 | 488.59 ± 0.23 (534.89) | 436.45 ± 0.23 (483.41) | 410.15 ± 0.12 (457.02) |
| fp_pool_warp_4 | 339.72 ± 0.11 (393.56) | 288.34 ± 0.33 (340.97) | 262.13 ± 0.05 (313.81) |
| fp_pool_warp_dire_4 (1× with the warps) | 231.18 ± 0.11 (232.06) | 179.50 ± 0.22 (180.78) | 153.38 ± 0.02 (154.48) |

- **The bank table** (`audio::pool::kWarpVoiceCosts`, n = 128): Mono 686.13, Poly2 2 × 410.15 = 820.30, Poly4
  4 × 262.13 = 1,048.52 cycles per sample. A full Poly4 bank costs 1.5 Mono banks' worth for four parts.
- **Where a Poly4 voice-sample goes** (a throwaway probe list, before the band change): the stage alone about 361 of
  then 417, its per-block configure 19, the SVF and amplifier 23, the pool around them about 14. Of the stage's 361,
  about 98 were data-cache stalls on the band tables: every band was 8 KB, and a saw and a triangle over four lanes
  touched up to eight of them (about 66 KB against the A9's 32 KB L1D). The same stage on one band cost 182, on four
  203, on eight 281, at the same 137 instructions. With the bands sized to their harmonics the stalls fall from 112.7 to
  7.2 cycles per voice-sample and the Poly4 bank from 416.90 to 313.81 (−24.7 %); a Mono bank touches only its own two
  bands and does not change (729.46).
- **Per block:** about 3,200 cycles per part (four `osc_block`s, each with a double-precision increment, four
  ratio-sine increments, the SVF's tan), against 970 for the BLEP voice.
- **Against the BLEP voice:** Poly4 262.13 against 49.00, 5.3× (6.4× through the FIR).
- **CPU pressure:** at 1× with its warps kept the Poly4 bank costs 153.38, 41 % less.
- **The census workload** (as for the BLEP voice): adaptive banks 810.4 cycles per sample on average, against 1,098.8
  for Poly4 banks only, 26 % less (896.2 and 1,315.5 through the FIR). The single voice in its Mono bank (686.13) is
  most of a warp sound's cost.
- **SRAM:** the stage's scratch is one buffer for every lane type (sized for Pack4, 12.0 KB: the allpass needs no
  stitched copy), and a 4-part warp pool is 13.4 KB (13.5 and 15.2 KB through the FIR, whose 46-input history each
  voice carried against the allpass's 6 values); this list is its own image because the BLEP pool beside it overflowed on-chip SRAM.
- **Packing:** without the envelope the warp voice is its solo bit for bit in every packing (`warp_pool_spec`); with it,
  within 2^-16 of the part's peak: the envelope's packing error is a gain error (2^-17.9 of the peak through the
  47-tap FIR, 2^-17.1 through the allpass half-band, whose output puts a different sample under the envelope's worst
  step).

### SUPER through the pool

Two SUPER sounds through the same pool (`WarpPoolSound`), osc 2 a triangle in each, the same controls (SUPER at
spread 0.36, seven copies): SUPER alone (1×: it is the only slot), and SUPER beside FM phase from osc 2 (2×). Cycles
per voice-sample, mean ± sd over three runs, 2026-11-30, with the copy step inline and one voice's copies in lanes
beside a read warp ("SUPER on one voice" below); the first build's figures in brackets.

| case | n = 32 | n = 64 | n = 128 |
|---|---|---|---|
| fp_pool_warp_super_1 | 614.25 ± 0.60 (654.75) | 556.13 ± 0.12 (598.99) | 526.42 ± 0.38 (569.44) |
| fp_pool_warp_super_2 | 543.41 ± 0.53 (591.90) | 488.08 ± 0.27 (554.59) | 460.41 ± 0.05 (527.32) |
| fp_pool_warp_super_4 | 397.90 ± 0.27 (407.79) | 343.81 ± 0.03 (354.30) | 316.17 ± 0.10 (330.98) |
| fp_pool_warp_super_pm_1 | 1,550.08 ± 0.24 (2,193.04) | 1,492.52 ± 0.22 (1,956.74) | 1,463.03 ± 0.10 (1,928.74) |
| fp_pool_warp_super_pm_2 | 1,330.63 ± 0.14 (1,469.38) | 1,274.92 ± 0.11 (1,415.23) | 1,247.02 ± 0.11 (1,353.29) |
| fp_pool_warp_super_pm_4 | 862.56 ± 0.18 (892.51) | 808.62 ± 0.28 (838.91) | 784.64 ± 0.27 (814.90) |

- **The bank tables** (`audio::pool::kWarpSuperVoiceCosts` and `kWarpSuperWarpedVoiceCosts`, n = 128):
  - SUPER alone: Mono 526.42, Poly2 920.82, Poly4 1,264.68;
  - beside a warp: Mono 1,463.03, Poly2 2,494.04, Poly4 3,138.56.

  `warp_costs_for(sound)` books a SUPER sound at seven copies whatever its count.
- **The 1× rule pays:** SUPER alone at 1× costs 316.17 per voice-sample on Poly4, near the plain voice's 264.74 at
  2×. Beside FM phase at 2× the same sound is 784.64, 3.0× the plain voice.
- **One voice beside a warp is still the dear case:** 1,463 cycles per sample in a Mono bank, about a sixth of the
  A9's 9,070 per sample at 44.1 kHz (1,929 before the copies went into lanes).
- **The plain voice** (the same runs, n = 128): Mono 669.40, Poly2 417.16, Poly4 264.74, dire 154.26, within 0.3 % to
  1.5 % of before, with the same instructions per sample: the code layout drift every image shows (below).

### SUPER on one voice: copies in lanes, and a mispredicted step

Three changes to the one-voice SUPER path, each measured against the copy-major build it replaced (interleaved rounds,
n = 128, cycles per sample):

| case | copy-major | copies in lanes, per sample | lanes beside a read warp only | and the copy step inline |
|---|---|---|---|---|
| fp_warp_super_x1_mono | 385.2 (474 in some runs) | 487.0 | 474.3 | 342.0 |
| fp_warp_super_pm_mono | 1,688.6 | 1,237.5 | 1,233.6 | 1,233.5 |
| fp_pool_warp_super_1 | 570.3 | 661.0 | 626.6 | 526.4 |
| fp_pool_warp_super_pm_1 | 1,928.7 | 1,457.6 | 1,474.8 | 1,463.0 |

- **Copies in lanes win only beside a read warp.** A voice's seven copies in two `Pack<f32, 4>` lanes, sample by
  sample, save the copies' arithmetic (instructions 1,650 → 896 per sample beside PM), but each sample's table indices
  must leave the vector pipeline for the gathers, and the next sample's phases wait on it: SUPER alone, with little
  arithmetic to hide that behind, idled 226 cycles per sample against 80. Summing the lanes a run at a time instead
  changed nothing (508 against 487). So one voice takes the lanes beside a read warp (FM phase, feedback, PW) and the
  copy-major passes otherwise; both sum in copy order, so the output is the same bit for bit.
- **The copy-major path's slow mode was one mispredicted branch per copy per sample.** SUPER alone on one voice
  measured 385 or 474 on byte-identical code, between images and between runs of one image, and so did every SUPER
  case (Poly4 included: hence their ± 6 to ± 15 spread). Its extra "instructions" were wrong-path ones: the bench's
  instruction event, 0x68, counts at renaming, so it includes what a mispredict flushes. Counting event 0x10 in its
  place showed 7.0 to 7.4 mispredicts per sample in every slow run (14 at 2×, 3 for three copies: one per copy per
  render sample), and 0.1 to 0.9 in the fast ones. The copy step (`super_step`) was a call per copy per sample, its slot
  tests and conditional return inside; inlined, six rounds showed no slow mode in any SUPER case, the spread fell
  below ± 0.1, and every SUPER case ran 4 % to 27 % under its old fast figure.
- **Layout drift:** across these images the plain cases moved by up to ± 3 % with unchanged instruction counts
  (the plain Mono pool voice 667 to 699; the plain Poly4 oscillators up 1 % to 4 % at the last step, PM on one voice
  17 % down), so a change of a few percent in a case whose code did not change is layout, not the change. A
  deterministic layout for the bench (aligned hot functions and loops) would tell them apart (TODO.md).

### Band table sizes

Band b of the saw and triangle sets holds 2^(10 − b) harmonics in `2048 >> ⌊b/2⌋` samples, at least 512
(`fp::band_size`): 2048, 2048, 1024, 1024, then 512 from band 4. Linear interpolation errs at a band's top harmonic
H by about π²H/(8N²), so no band is worse than band 0; the floor keeps an unwarped saw high in pitch, and the sine
band, near −92 dB (the warp alias gate's RING and AM: −91.65 and −95.16 dB at 2×, against −110 with 2048 everywhere;
a 256 floor measured −76). A set is 38 KB instead of 90 KB. `float_warp`'s cases at n = 128 after the change, per
voice-sample: table saw 31.35 (31.55 before), dry 1× 28.48 (33.92), dry 2× 108.44 (127.97), PM 140.55 (165.55), PM with
feedback 149.52 (176.38), FM linear 140.97 (147.11), hard sync 128.16 (138.10), squeeze 143.13 (162.53), harmonic
145.53 (177.99), fold 158.55 (182.05), two slots 172.74 (188.94), PM on one voice 307.90 (309.90), the decimator alone
51.69 (51.69).

### The decimator's outputs two at a time

Two outputs' windows share 45 of their 47 inputs, so computing outputs in pairs halves the decimator's loads (27 per
pair instead of 50). Three forms against the decimator as above, three rounds of one image each on the rig
(2026-11-29), n = 128, cycles per voice-sample:

| form | fp_halfband_poly4 | fp_warp_dry_x2_poly4 | fp_warp_pm_mono |
|---|---:|---:|---:|
| one output at a time | 51.68 ± 0.01 | 109.16 ± 0.02 | 310.23 ± 0.17 |
| pairs | 57.34 ± 0.01 | 114.21 ± 0.03 | 291.12 ± 0.14 |
| pairs, the taps in three q registers taken by lane | 52.38 ± 0.01 | 109.19 ± 0.02 | 291.05 ± 0.33 |
| pairs for the scalar only (kept) | 51.54 ± 0.01 | 109.52 ± 0.04 | 291.12 ± 0.48 |

- **Pack4 is not load-bound.** A pair's two windows and the twelve hoisted tap vectors do not fit sixteen q registers:
  the paired loop gained 20 stack stores and 37 stack loads per pair (against 22 loads and no stores for two single
  outputs). Taking the taps by lane (`vmul.f32 q, q, d[n]`, the taps hidden from the optimiser with an empty asm so
  their splats are not hoisted back) removed most of that and only drew level: about 25 issue-empty cycles per
  voice-sample in every form, so it waits on the NEON pipe's issue and latency, not on the loads. Fewer operations
  (a shorter FIR, or an allpass half-band) is what is left for it.
- **The scalar gains.** One voice has the registers to spare, and the pair's two chains fill each other's stalls:
  PM on one voice is 19 cycles (6 %) cheaper at every block size (328.1 → 310.1 at n = 32, 316.5 → 297.7 at 64).
  The kept form pairs only the scalar; Pack4 is within a cycle of before (−0.6 at n = 32, up to +1.0 at 128).
- Every form gives the same outputs bit for bit (`halfband_spec`: each output equals its window alone).

### Fewer operations: a shorter FIR and an allpass half-band

Two ways to fewer operations, timed alone (`fp_halfband_*`, `DELUGE_DSP_BENCH_ONLY=halfband`) beside the 47-tap FIR,
three rounds of one image on the rig (2026-11-29), n = 128, cycles per voice-sample. The stopbands are f32-coefficient
designs over 0.3 to 0.5 of the input rate, the passband to 0.2 in every case:

| decimator | stopband | operations per output | Poly4 | Mono |
|---|---:|---|---:|---:|
| FIR, 47 taps (kHalfbandTaps) | −75.2 dB | 12 mul, 24 add | 51.54 ± 0.00 | 60.63 ± 0.00 |
| FIR, 35 taps (the same method at 9 taps) | −57.4 dB | 9 mul, 18 add | 39.73 ± 0.01 | 62.45 ± 0.05 |
| allpass, 4 coefficients | −70.0 dB | 4 mul, 8 add | 11.92 ± 0.00 | 46.37 ± 0.01 |
| allpass, 5 coefficients | −86.9 dB | 5 mul, 10 add | 14.71 ± 0.00 | 63.42 ± 0.01 |
| allpass, 6 coefficients | −103.8 dB | 6 mul, 12 add | 21.01 ± 0.00 | 58.46 ± 0.00 |

- **The allpass half-band** (`fp::AllpassHalfbandDecimator`, `src/dsp/fp/filter/allpass_halfband.cppm`: two paths of
  first-order sections at the output rate, de Soras' elliptic design) is 3.5× to 4.3× cheaper than the 47-tap FIR on
  Poly4 at a comparable or better stopband. Its sections are recursive, but four voices in the lanes keep the NEON
  pipe busy: 6 issue-empty cycles per voice-sample against the FIR's 25.
- **One voice is latency-bound.** Each path is a serial chain of sections; taking the scalar's two paths as the two
  lanes of a `Pack<f32, 2>` (sections i and i + 1 sit on different paths) ran them side by side: 4 coefficients
  57.38 → 46.37, 6 coefficients 80.68 → 58.46, bit for bit the one-path-at-a-time form. An odd count leaves the newer
  path's last section alone and scalar, so 5 coefficients gain less (74.50 → 63.42).
- **The shorter FIR** saves a quarter of the operations and a quarter of the cycles on Poly4, and nothing on one voice
  (it is unpaired); the allpass does better on both at a better stopband.
- **The alias gate barely moves.** With each decimator in `warp_alias_spec`, every mode's 2× alias share is within
  0.8 dB of the 47-tap FIR's except FM linear, which gains with the stopband (−55.0 dB with the FIR, −57.3 with 4
  coefficients, −66.5 with 6): the warps' alias is mostly folded in the 2× render itself, below the decimator's band.
- **The engine takes the 4-coefficient form** (`warp::Decimator`, `src/dsp/fp/warp/warp_osc.cppm`). `float_warp` after
  the change, three rounds, n = 128, the 47-tap FIR's figures in brackets: dry 2× 68.55 (109.52), PM 96.44 (138.01),
  PM with feedback 109.46 (151.32), FM linear 100.91 (142.27), hard sync 84.43 (125.76), squeeze 102.96 (144.29),
  harmonic 105.58 (146.85), fold 116.60 (157.53), two slots 131.16 (172.49), PM on one voice 274.18 (291.12); the
  decimators alone as `fp_halfband_allpass_*` and `fp_halfband_fir_*`. The dry 2× path is now 2.4× the 1× path
  (28.46), its decimator 17 % of it.

## Float wavetable

The `float_wavetable` list (`docs/dev/device_benchmarking.md`) is the layout probe for the float warp engine's two
wavetable shapes (T0 of `docs/superpowers/specs/2026-11-30-float-warp-wavetable-design.md`): a synthetic int16 table
in the float band geometry, read bilinearly at 1× by the flat loop (WAVETABLE) and the rotated loop (WAVETABLE_2D) of
`dsp::fp::wt_probe`, over four voices (110 Hz · 1.5^lane) unless a case ends in `_mono`. Two gather forms: `staged`
is Argon's gathers with 32-bit offsets at the layout's entry width (`LoadGatherOffsetBytes[Widen]`: a scalar load
per lane, assembled into the vector), `lanes` Argon lane loads (`vld1`/`vld2`/`vld4` to a lane). Three images, three
rounds each, interleaved, on 15ae01808 (Argon aa7d06f) on the rig, 2026-11-30. Cycles per voice-sample, mean ± sd;
stalls per voice-sample at n = 128. Controls: `calibration_loop` 32.02, `delay_feedback_chain_analog` 165.93,
`delay_feedback_chain_digital` 12.41 in every image, the table saw 30.87–30.88.

**The flat read (WAVETABLE)**, 64 frames unless named:

| case | n = 32 | n = 64 | n = 128 | dc stall |
|---|---:|---:|---:|---:|
| fp_table_saw_poly4 (reference) | 31.64 ± 0.01 | 31.14 ± 0.01 | 30.88 ± 0.00 | 0.00 |
| frame-major, staged | 55.01 ± 0.01 | 54.88 ± 0.01 | 54.81 ± 0.00 | 0.00 |
| frame-major, lanes | 38.38 ± 0.01 | 38.22 ± 0.00 | 38.14 ± 0.00 | 0.00 |
| phase pairs, staged | 42.79 ± 0.06 | 42.58 ± 0.05 | 42.63 ± 0.02 | 0.32 |
| phase pairs, lanes | 38.50 ± 0.03 | 38.32 ± 0.02 | 38.33 ± 0.01 | 0.23 |
| frame pairs, staged | 44.49 ± 0.03 | 44.37 ± 0.00 | 44.32 ± 0.01 | 0.01 |
| frame pairs, lanes | 38.80 ± 0.00 | 38.65 ± 0.01 | 38.57 ± 0.01 | 0.00 |
| frame-major, staged, 256 frames | 55.00 ± 0.00 | 54.87 ± 0.00 | 54.81 ± 0.01 | 0.00 |
| frame-major, lanes, 256 frames | 38.38 ± 0.00 | 38.22 ± 0.00 | 38.14 ± 0.00 | 0.00 |
| frame-major, staged, 8 frames | 55.00 ± 0.00 | 54.87 ± 0.01 | 54.81 ± 0.00 | 0.00 |
| frame-major, one voice | 85.60 ± 0.02 | 85.34 ± 0.01 | 85.14 ± 0.01 | 0.00 |

**The rotated read (WAVETABLE_2D)**, 256 frames unless named:

| case | n = 32 | n = 64 | n = 128 | dc stall |
|---|---:|---:|---:|---:|
| frame-major, lanes, 0° | 53.49 ± 0.04 | 53.25 ± 0.03 | 53.12 ± 0.01 | 0.02 |
| frame-major, lanes, 20° | 55.00 ± 0.11 | 54.51 ± 0.12 | 54.44 ± 0.07 | 1.32 |
| frame-major, lanes, 45° | 56.33 ± 0.23 | 55.43 ± 0.05 | 55.25 ± 0.12 | 2.12 |
| frame-major, lanes, 90° | 75.88 ± 0.32 | 74.27 ± 0.08 | 73.59 ± 0.06 | 20.48 |
| frame-major, staged, 45° | 74.04 ± 0.25 | 73.17 ± 0.18 | 73.12 ± 0.14 | 1.55 |
| frame-major, staged, 90° | 88.61 ± 0.40 | 86.85 ± 0.16 | 85.96 ± 0.08 | 16.99 |
| 4 × 4 tiles, lanes, 20° | 79.65 ± 0.22 | 79.02 ± 0.06 | 78.75 ± 0.08 | 2.12 |
| 4 × 4 tiles, lanes, 45° | 78.81 ± 0.17 | 77.84 ± 0.02 | 77.56 ± 0.01 | 0.93 |
| 4 × 4 tiles, lanes, 90° | 77.01 ± 0.02 | 76.75 ± 0.01 | 76.63 ± 0.00 | 0.01 |
| 4 × 4 tiles, staged, 45° | 82.06 ± 0.09 | 81.32 ± 0.05 | 81.15 ± 0.05 | 0.75 |
| 4 × 4 tiles, staged, 90° | 80.97 ± 0.01 | 80.72 ± 0.01 | 80.62 ± 0.00 | 0.01 |
| frame-major, lanes, prefetch, 45° | 89.41 ± 0.10 | 88.93 ± 0.05 | 88.69 ± 0.03 | 0.49 |
| frame-major, lanes, prefetch, 90° | 105.32 ± 0.26 | 103.98 ± 0.55 | 103.28 ± 0.17 | 14.76 |
| 4 × 4 tiles, lanes, prefetch, 45° | 164.47 ± 0.04 | 164.04 ± 0.02 | 163.84 ± 0.01 | 0.16 |
| 4 × 4 tiles, lanes, prefetch, 90° | 164.22 ± 0.01 | 163.86 ± 0.00 | 163.68 ± 0.00 | 0.00 |
| frame-major, one voice (staged), 45° | 135.08 ± 0.20 | 134.28 ± 0.03 | 133.59 ± 0.02 | 0.41 |
| frame-major, lanes, 45°, 64 frames | 53.64 ± 0.09 | 53.37 ± 0.09 | 53.21 ± 0.02 | 0.10 |
| 4 × 4 tiles, lanes, 45°, 64 frames | 77.64 ± 0.06 | 77.56 ± 0.03 | 77.26 ± 0.02 | 0.67 |
| 2 × 2 quads, lanes, 45°, 64 frames | 52.79 ± 0.08 | 52.74 ± 0.04 | 52.75 ± 0.03 | 0.91 |
| 2 × 2 quads, lanes, 90°, 64 frames | 113.98 ± 0.18 | 113.92 ± 0.23 | 113.67 ± 0.14 | 61.55 |
| 2 × 2 quads, staged, 45°, 64 frames | 60.23 ± 0.11 | 60.00 ± 0.08 | 59.72 ± 0.02 | 1.09 |
| 2 × 2 quads, staged, 90°, 64 frames | 118.68 ± 0.45 | 118.88 ± 0.15 | 118.89 ± 0.08 | 60.00 |

- **Lane loads win in every layout.** Frame-major's flat read is 38.14 against 54.81 staged (−30 %), its rotated read
  at 45° 55.25 against 73.12. The staged gather issues a scalar load per lane and assembles the vector from core
  registers (26–27 issue-empty cycles per voice-sample against 20); the lane loads go straight into the NEON register,
  and a `vld2.16` to a lane brings a sample and its neighbour in one instruction.
- **The pair layouts buy nothing over frame-major.** With lane loads frame-major already loads a phase pair per
  instruction (`vld2.16`), so phase pairs (38.33) and frame pairs (38.57) cost the same loads for twice the memory.
  Staged, pairs halve the gathers (42.6 and 44.3 against 54.8) but stay behind frame-major's lane loads.
- **The flat read never misses.** It touches two frames at one index, walking along the phase: 256 frames cost what 8
  do (38.14, no stall). The wavetable shape is the table saw plus the second frame's loads and blend: 7.3 cycles.
- **The rotated read misses only when it walks the frames fast.** At 20° and 45° the stalls are 1–2 cycles; at 90°
  every sample moves about a frame (4 KB apart in band 0), and the stalls are 20 cycles of 73.6. Rotation's arithmetic
  is 15 cycles over the flat read (53.12 at 0° against 38.14).
- **Tiles trade the stalls for arithmetic and lose.** 4 × 4 tiles keep the 90° read in its lines (0.01 stall) but their
  addressing (the tile-row split, two selects for the crossing offsets, four separate `vld1.16` per lane) costs 77–79
  at every angle, more than frame-major's worst (73.6).
- **Quads are 1 % faster at 45° and much slower at 90°.** One `vld4.16` per lane gives 52.75 against 53.21 at 64
  frames, for four times the memory; at 90° the 4× table thrashes (61.6 stall cycles, 113.7).
- **Prefetch costs more than it saves.** The prefetch case also recomputes the next cell's address in full (an
  affine step would be cheaper), but even at 90° it removes only about 6 stall cycles while adding 30; with tiles its
  second address doubles the arithmetic (164).
- **One voice:** the flat read 85.14, the rotated 133.59 at 45° (scalar loads; a voice has no lane form).

**Decision (2026-11-30):** both shapes store frame-major (the 1× layout, so the memory rule's ×2 and ×4 layouts are
moot) and read it with lane loads, without prefetch: WAVETABLE 38.14 (target ≤ 45), WAVETABLE_2D 55.25 at 45° and
256 frames (target ≤ 60), 73.59 at 90° (reported, not booked). The other layouts and gather forms are gone from the
probe; their figures stay here. The lane gather the reads need — de-interleaving lane loads from 32-bit offsets — is
the Argon operation to add (its `LoadGatherOffsetBytesWiden` is the staged form above).

**After the cut** (the probe keeps frame-major and lane loads; `float_wavetable` is now one image of 13 cases), three
rounds, n = 128: flat 38.14 (64 and 256 frames), rotated 53.13 at 0°, 54.03 at 20°, 54.86 at 45°, 73.11 at 90° (256
frames), 53.18 at 45° (64 frames), one voice 85.14 flat and 133.52 rotated: within 1 % of the probe's figures, the
controls unchanged.

### The WAVETABLE shape in the engine (T2)

`fp::warp::Osc` reads a built table as `Shape::WAVETABLE` (`float_warp` list: `fp_warp_wt_*`, a PLAIN table built from
the list's synthetic source, lane l at position 0.35 + 0.15·l, 110 Hz · 1.5^l). Three rounds, 2026-12-01, within 0.5 %;
cycles per voice-sample, n = 64:

| case | cycles |
|---|---:|
| `fp_warp_wt_flat_x1_poly4` (64 frames, 1×, no slots) | 55.03 |
| `fp_warp_wt_flat_x1_f256_poly4` (256 frames) | 55.06 |
| `fp_warp_wt_flat_x1_mono` | 110.68 |
| `fp_warp_wt_pm_poly4` (FM phase, 2×, with the decimator) | 149.2 |
| beside them: `fp_warp_dry_x1_poly4` (the saw through the engine) | 28.24 |
| beside them: `fp_table_saw_poly4` (the saw alone) | 31.12 |
| T0's probe flat loop alone (above) | 38.14 |

That was over the design's budget (WAVETABLE ≤ 45, §4). The engine costs the saw nothing (28.2 through it against
31.1 alone); the PMU put the extra in core instructions (30.2 per voice-sample against the probe's 17.9, NEON 18.7
against 16.3): the read reached the table and band through `OscModes::table` and the block, which the output's stores
may alias, so the compiler reloaded and recomputed them every sample. T2b (three rounds, 2026-12-01, within 0.2 %):

| case, n = 64 | T2 | loaded once per loop | and a held position's frame once per block |
|---|---:|---:|---:|
| `fp_warp_wt_flat_x1_poly4` | 55.03 | 48.04 | **36.34** |
| `fp_warp_wt_flat_x1_f256_poly4` | 55.06 | 48.05 | 36.35 |
| `fp_warp_wt_flat_x1_mono` | 110.68 | 113.19 | 74.92 |
| `fp_warp_wt_pm_poly4` | 149.2 | 134.9 | 112.3 |

- **Loaded once per loop** (`WavetableReader`): the table's base, frames and the band's offset, bits, row and gain in
  registers. 48.0 is also what a block costs whose position moves: the per-sample ramp, frame and fraction.
- **A held position** (every lane's ramp step 0, the common case between modulation steps): the frame's row offset and
  fraction are resolved once for the block (`wavetable::frame_at`, then `read_cell` per sample), 36.3: under the budget
  and under T0's bare loop (38.14). Both loops are bit-identical to T2's (the warp specs' digests unchanged).
- The frame count does not matter (64 and 256 within 0.1 %): the read is not cache-bound at these pitches.

### The WAVETABLE_2D shape in the engine (T3)

`Shape::WAVETABLE_2D` (`float_warp` list: `fp_warp_wt2d_*`, a ROTATING table built from the list's synthetic source,
lane l at position 0.35 + 0.15·l, 110 Hz · 1.5^l, 1×). Three rounds, 2026-12-01, within 0.3 %; per voice-sample, n = 64,
with the PMU per voice-sample:

| case | cycles | instructions | NEON | D-cache stall |
|---|---:|---:|---:|---:|
| `fp_warp_wt2d_a45_f256_poly4` | 106.3 | 57.3 | 28.0 | 12.6 |
| `fp_warp_wt2d_a90_f256_poly4` | 114.5 | 57.3 | 28.0 | 20.7 |
| `fp_warp_wt2d_a45_f64_poly4` | 96.6 | 57.3 | 28.0 | 3.1 |
| `fp_warp_wt2d_a45_mono` | 184.9 | 164.3 | 4.1 | 0.8 |
| T0's probe rotated loop, lane loads, 45°, F = 256 | 55.4 | 24.4 | 22.3 | |

**Over the design's budget** (WAVETABLE_2D ≤ 60 at 45°, F = 256, §4) by 46 cycles at T3. T3b (2026-12-01), one step at
a time at 45°, F = 256, each bit-identical to T3 from rest (the intermediate rows one round each, their captures not
kept; the last two rows three rounds each, within 0.4 %):

| step | cycles | instructions |
|---|---:|---:|
| T3 | 106.3 | 57.3 |
| the feedback span apart; the previous read phase and the rotation in locals (they were reached through the block and state, which the output's stores may alias, every sample); the event lists no longer zeroed each call | 94.6 | 44.0 |
| wraps tested once per 8 samples, a group with one replayed (the per-sample test moved a NEON mask to a core register, which stalls the A9); `phase_of` unclamped where a rotation cannot reach the clamp | 92.3 | 43.1 |
| no slots: the read steps the phasor itself (no phasor pass, no phase buffer); a held position one value for the span | 81.6 | 34.5 |
| the span split into functions for clang-tidy's complexity bound (65d017c84) | 84.7 | 36.4 |
| the slotless read steps the phasor from the phasor, not the last read phase, and writes it to the phase buffer (a sync master's source; T3b's review) | 84.2 | 36.7 |

As committed (captures `.superpowers/estate/bench/wavetable-t3b-fix/`, rounds within 0.2 %): `fp_warp_wt2d_a45_f256_poly4`
84.2, `_a45_f64_poly4` 72.3, `_a90_f256_poly4` 92.7, `_a45_mono` 154.3; the flat cases 36.7 and the saw through the
engine 27.5 (T3's 2-cycle rise was placement). **Still over the budget by 24.**
The read loop itself is now about the probe's (105 instructions a Pack4 sample, 26 a voice-sample, against the probe's
24.4); what remains is stalls (issue-empty 51 a voice-sample, the probe's 32): the loop holds more live values
than the 16 q registers (the rotation, the band, the gain, the ramp, the wrap mask) and reloads five a sample from the
stack, and the D-cache stall at 256 frames (14 at 45°, 22 at 90°) the probe paid too. Further steps would be
structural: the rotation's x and y stepped incrementally (both are affine in the phase within a cycle) instead of
recomputed from it, or the frame offset carried in integers.

### SCAN (T4)

SCAN (a warp slot moving the frame position by signal · depth · ½ · wet each sample) at 2x, the case's depth 0.6, the
modulator the warp cases' triangle; `float_warp` list, three rounds, 2026-12-01, within 0.5 % (captures
`.superpowers/estate/bench/wavetable-t4/`); per voice-sample at the output rate, n = 64:

| case | cycles | beside it |
|---|---:|---|
| `fp_warp_wt_scan_poly4` (WAVETABLE, 64 frames) | 153.3 | `fp_warp_wt_pm_poly4` 117.6; the saw's `fp_warp_pm_poly4` 94.2 |
| `fp_warp_wt2d_scan_poly4` (WAVETABLE_2D, 45°, 256 frames) | 287.0 | slotless at 1x 87.3 |

The spec books no SCAN budget (§4); the pool's cost terms (T5) must book these. A rotated read under SCAN takes none of
T3b's fast paths (SCAN is a slot, so the phasor pass runs, and the position moves every sample, so nothing is held),
and at 2x it runs twice per output sample. In this build the slotless 2D cases measured 87.3 (45°, F = 256), 75.9
(F = 64) and 96.1 (90°), about 3 above T3b's capture with that code unchanged: placement.

### The pool's wavetable voices (T5)

The warp voice through the pool with osc 1 on a wavetable shape, osc 2 the triangle, each class at its costliest
recipe; `float_pool_warp` list (`DELUGE_DSP_BENCH_ONLY=fp_pool_warp_wt`: the whole list no longer fits one image),
three rounds, 2026-12-01, within 0.25 % (captures `.superpowers/estate/bench/wavetable-t5/`); per voice-sample at the
output rate, n = 128 (medians):

| case | 1 part | 2 parts | 4 parts |
|---|---:|---:|---:|
| `fp_pool_warp_wt_*`: WAVETABLE (64 frames), FM linear at wet 0.5 + SCAN, 2x | 1,013.36 | 690.30 | 480.74 |
| `fp_pool_warp_wt2d_*`: WAVETABLE_2D (45°, 256 frames), as wt, 2x | 1,203.08 | 998.12 | 928.64 |
| `fp_pool_warp_wt_super_*`: WAVETABLE_2D with SUPER (seven copies) alone, 1x | 1,629.83 | 1,180.81 | 895.97 |
| `fp_pool_warp_wt_super_warped_*`: as wt_super with FM linear at wet 0.5, 2x | 6,264.12 | 4,225.79 | 3,055.19 |

The bank tables (`audio::pool::kWarpWavetableVoiceCosts`, `kWarpWavetable2dVoiceCosts`, `kWarpSuperWavetableVoiceCosts`,
`kWarpSuperWarpedWavetableVoiceCosts`) are these as 1 ×, 2 × and 4 × the voice-sample figure. `warp_costs_for` books
each class a sound holds (SUPER on a VA shape; each oscillator on a wavetable shape, SUPER's table by the sound's
rate, else its shape's) and sums them: two oscillators each of a class cost about both.

- Each recipe is its class's costliest: a phasor warp below full wet adds a second (dry) read each sample, and SCAN
  moves the position every sample, so neither the flat read's frame-once path nor T3b's held 2D path runs. A first
  measurement on cheaper recipes (FM phase + fold, position held) gave the 2D voice 497.93 at 4 parts against 928.64
  here: booking from it would cull late. SUPER's reads take no held path, so SUPER alone is its recipe as it stands.
- The cases read a table in the built layout whose samples are a hash, not a built table: the read's work and memory
  traffic depend on the layout, and linking the table builder beside the pool overflows the image's on-chip SRAM.
- SUPER on 2D runs a rotated read per copy per sample, and with a dry blend two: seven copies beside a blended warp at
  2x is 6,264 cycles a sample for one voice, about 69 % of the A9 at 44.1 kHz. A grouped wrap test per copy (T3b's)
  and a shared frame resolve across copies are the levers if this must come down.

### The table build

The `float_wavetable` image also times the build (`wavetable::TableBuilder`, `src/dsp/fp/wavetable/`) before its
cases: `BENCH-INFO` lines, PMU cycles, caches as the previous build left them, the transforms built first. The source
is 2048-sample cycles of a sine morphing to a naive saw; since T1c it is mixed from two precomputed cycles, so the
figures are the build from samples in memory (a file's read is the loader's). T1 is the first build (996b8514e); T1b
factors the frame map and blocks it; T1c synthesises each band twice in L1 instead of through an SDRAM band buffer, and
makes the bench's source cheap.
Three rounds each, 2026-11-30/12-01, within 0.1 % of each other:

| build or part | T1 | T1b | T1c | T1c at 400 MHz |
|---|---:|---:|---:|---:|
| plain, 256 frames | 479.6 M | 390.0 M | 352.3 M | 0.881 s |
| rotating, 256 frames | 3,557.3 M | 603.2 M | 565.3 M | 1.413 s |
| rotating, 8 frames (upsampled to 64) | 117.7 M | 85.0 M | 88.3 M | 0.221 s |
| plain, 300 frames (resampled to 256) | — | 1,230.6 M | 1,185.1 M | 2.963 s |
| frame map 256 → 256 | 2,832.4 M | 199.8 M | 199.8 M | 0.500 s |
| 256 forward transforms, 2048 points | 24.3 M | 24.3 M | 24.3 M | 0.061 s |
| 256 inverse transforms, 2048 points | 23.7 M | 23.7 M | 23.7 M | 0.059 s |

### The cached load (T6a)

A float wavetable loads through the audio file manager (`storage::FloatWaveTable`, `AudioFileType::FLOAT_WAVETABLE`
and `_2D`). It hashes the source's audio data, adopts the card's record (`DELUGE/WTCACHE/<hash>.WTP|.WTR`) when it is
that source's, and otherwise builds from the source and writes the record. The `DELUGE_WAVETABLE_LOAD_BENCH` image
(`src/deluge/bench/wavetable_load_bench.h`) writes a 256-cycle, 2048-sample, 16-bit WAV (1 MiB of audio), then loads it
as each kind twice, the first evicted before the second. Three rounds, 2026-12-01, the rig's card; the second round's
figures, the others within 2 %:

| load | total | hash the source | read the record | build | write the record |
|---|---:|---:|---:|---:|---:|
| plain, first (built) | 3.86 s | 0.25 s | — | 1.16 s | 2.43 s |
| plain, cached | 0.995 s | 0.25 s | 0.74 s | — | — |
| rotating, first (built) | 4.39 s | 0.25 s | — | 1.78 s | 2.35 s |
| rotating, cached | 0.974 s | 0.25 s | 0.72 s | — | — |

- The cached load meets §3.4's 1 s budget, with little to spare (0.97 to 0.995 s over the rounds): about 0.25 s hashing the 1 MiB source (about 4 MB/s
  through the header parse's `FileByteSource` in 1 KiB pieces) and 0.72 s reading the 4.8 MB record (about 6.7 MB/s in
  32 KiB pieces). Larger reads for the hash are the first lever.
- A build here includes reading and converting the source's cycles through `WaveTableCycleReader` (the rotating
  build 1.78 s against the in-memory 1.41 s above), and writing the record about 2 MB/s.
- A first load costs about 4 s for 256 frames; every later load of that file is the cached load.
- After the review's fixes (the rebuild reads through its own file, by cluster index), the check's WAV puts its audio
  40000 bytes in, past the first cluster, and checks the built table's first frame is the source's sine; three rounds,
  2026-12-01, failures=0. The cached loads there: plain 0.995 to 1.008 s, rotating 0.986 to 0.998 s (hash 0.26 s, read
  0.71 to 0.74 s). That is at the 1 s budget, and over it by up to 8 ms for the plain kind: the hash's larger reads
  are needed before T6b adds any per-load work.
- Larger reads (2026-12-01). A probe split the hash pass: 235 ms reading the 1 MiB through the header parse's byte
  source in 1 KiB pieces, 24 ms in FNV-1a. Reading 1 MiB through an `io::File` took 166 ms in 32 KiB pieces, 145 ms
  at 64 KiB, 135 ms at 128 KiB and 127 ms at 512 KiB. The hash now reads the source's own file in 128 KiB pieces
  (`hash_file_range`), and the record is read and written in 512 KiB pieces straight to and from the table's block.
  Three rounds, failures=0:

  | load | total | hash | read the record | build | write the record |
  |---|---:|---:|---:|---:|---:|
  | plain, first (built) | 3.18 to 3.20 s | 0.21 s | — | 1.16 s | 1.80 to 1.82 s |
  | plain, cached | 0.819 to 0.831 s | 0.21 to 0.22 s | 0.60 s | — | — |
  | rotating, first (built) | 3.75 to 3.77 s | 0.21 to 0.22 s | — | 1.77 s | 1.75 to 1.78 s |
  | rotating, cached | 0.823 to 0.828 s | 0.21 to 0.22 s | 0.60 s | — | — |

  The cached load is now 0.83 s at most, under the 1 s budget with about 17 % to spare. What is left: the record's
  0.60 s is the card's read rate (about 8 MB/s at 512 KiB); the hash spends about 50 ms more than its reads and FNV-1a
  account for, which a probe has not split yet, and 24 ms in FNV-1a (a word-wide hash would cut it, at the price of a
  record version bump).

T1b and T1c's sources differ: T1b's figures include about 56 M of per-sample `sine_unit` source generation that T1c's
do not. Like for like, T1b's builds are about 334 M (plain) and 547 M (rotating), so T1c's synthesis is about 17 M
(5 %) slower, not faster: every T1b → T1c gain in the table is the bench's source.

- **The FFT is not the cost.** A 2048-point float transform (the Ne10-derived port) takes about 93,000 cycles, 45 per
  sample, either way.
- **The frame map, through its layout.** T1 applied the dense 256 × 256 weights row by row, streaming all 256 input
  spectra (2 MB, SDRAM) for each output frame: 134 M multiply-adds at about 21 cycles each. The map's DCT-I keeps only
  `rank` indices (64 at a 256-frame rotating table's cutoff of 32 cycles), so T1b applies it as two thin factors (67 M
  multiply-adds), one 16-float column block at a time. Blocking alone did not help: a block's source columns sit 2048
  floats (8 KiB) apart, a power-of-two stride that maps every frame to the same L1 sets (1.42 G cycles). Copying each
  block's columns into a contiguous panel first brought it to 3 cycles a multiply-add (200 M: 77 M instructions, 67 M
  D-cache stall, 127 M issue-empty). Tried and dropped: a 32-float block (218.8 M); multiplying by lane, four weights a
  load (246 M — LLVM expands the A9's `vmla` into `vmul` + `vadd`, so the lane form only reorders the loop); the two
  stages run apart so each factor stays in L2 alone (195.6 M, 2 %, not worth a 2 MiB scratch).
- **The synthesis.** T1b held each band's frames in a 2 MiB f32 buffer to save the second inverse pass. The profile
  (temporary split lines, `.superpowers/estate/bench/wavetable-t1b-profile/`; plain 256: add phase 95 M of which the
  source 61 M, finish 295 M: synthesis into the buffer 140 M, the same into L1 94.6 M, peak and quantise 140 M with
  116 M D-cache stall) timed the buffer's read-back together with the table's SDRAM writes, and the plan credited it
  all to the read. T1c synthesises twice into one L1 frame (peak, then quantise) and zeroes the bins once per band:
  about 17 M slower than the buffer, since the table writes remain and the second inverse costs more than the read
  it saves. It is kept for the 2 MiB of SDRAM it frees; a profile line that mixes reads and writes cannot be credited
  to the read alone.
- **Against the budget** (a 256-frame rotating table under 1 s, the wavetable design §3.4): 1.41 s. The design now
  caches built tables on the card, so the build is a once-per-file cost (§3.4).
- **Long sources:** 300 frames resample through rank-256 factors (291 M multiply-adds) in 2.96 s. Larger sources are
  unmeasured; the panel outgrows L1 above about 280 frames, so up to the 1024-cycle cap the cost grows faster than
  the cycle count.

## Per-block divides

The voice's per-block ramp steps (a level's change over the block, divided by the block's length) and the time-stretch
ratio that undoes a pitch change called the software divide: the A9 has no integer divide instruction. From upstream's
#5256, the ramps divide by a reciprocal from a table (`base::numeric::divide_by_small`, `deluge.base.numeric.divide`,
exact for every dividend and divisors up to 256, the FPU past them; a ramp's step is `dsp::ramp_step`), and the sample source keeps the last time-stretch ratio, whose 64-bit divide reruns
only when the pitch changes. Measured on 2026-11-11 with the stream bench (Cordae playing, then Glitchy_2 loaded while
it plays), three interleaved runs of each image, cycles per voice block from `STREAM-BENCH-RENDER`:

| phase | before (mean, range) | after (mean, range) | delta |
|---|---:|---:|---:|
| steady | 21,069 (21,030-21,125) | 20,620 (20,552-20,747) | -2.1% |
| load while playing | 21,160 (20,855-21,319) | 20,632 (20,238-20,953) | -2.5% |

The steady ranges are apart. The Sound's patching (`sound_patch`, the matrix evaluator) moved by +39 cycles a block
in the same images with its code unchanged: the evaluator moved from a 16-byte-aligned address to a 4-byte-aligned one.
## Physical-modelling slice

The `physical` list (`DELUGE_DSP_BENCH_CASES=physical`) times `fp::ModalBank` and `fp::String`
(see [the architecture doc](dsp_next_component_architecture.md#physical-modelling-floatphysical-floatdelay)), every case
under flush-to-zero over 128-sample blocks, configured once at setup from the voicing layer at 44.1 kHz:

- `fp_modal_{16,32,64}_mono`: one resonator of M modes at 110 Hz (structure 0.4, brightness 0.6, damping 0.6, spread
  0.7), from the noise input.
- `fp_modal_64_poly4`: four 64-mode resonators, lanes as voices, at 110·(1 + l/4) Hz; per channel-sample.
- `fp_modal_64_bank4`: `Bank<ModalBank<16>, 4, mix::Sum>`, one 64-mode resonator with lanes as modes; per input sample.
- `fp_modal_64_configure`: one block's `modal_voicing<64>` and `configure` with no render, the structure moving every
  block: the per-block cost, read apart from the per-sample one.
- `fp_string_{plain,dispersion}_{mono,poly4}_{contiguous,interleaved}`: the string at 110 Hz (Mono) or 110, 147, 196
  and 262 Hz (Poly4), structure 0.25 (PLAIN) or 0.9 (DISPERSION, noise modulation on), in each line layout.
- `fp_string_low_poly4`: four strings at 15, 18, 21 and 24 Hz, all in the reduced-rate range.
- `fp_reciprocal_{hw,portable}_poly4`: 1/x over four lanes, NEON's estimate with two Newton steps (the library's
  `reciprocal`) against a bit-trick seed with three, written in the bench only.

**Measured** on 2026-11-10 (763cb0d74, the bench's case state in SDRAM, as in [Bench placement](#bench-placement)),
medians of three runs of one image, n = 128, cycles per sample (per channel-sample for Poly, per input sample for the
bank); the runs agree to within 0.8 cycles but for `fp_modal_64_mono` (8.7) and `fp_modal_64_bank4` (3.5). The same
list with the case state in SRAM read within 0.8% on every case.

- **The contiguous layout stays.** It is faster than the interleaved one on every string case: 9% in Mono PLAIN
  (368.1 against 406.4), 15% in Poly4 PLAIN (241.6 against 282.6), 14% in Mono DISPERSION and 13% in Poly4
  DISPERSION. `CONTIGUOUS` remains the default; `INTERLEAVED` is still in `delay_line.cppm`, its specs and these cases,
  to be removed.
- **Lanes as modes win for one voice.** One 64-mode resonator costs 2,466 cycles a sample in `Mono`, 1,500 in
  `Bank<ModalBank<16>, 4>` (1.64x) and 1,330 a voice in `Poly<ModalBank<64>, 4>` (1.85x). `Mono` runs the VFP: 2,429
  instructions a sample, 23 of them NEON.
- **The reduced-rate strings cost what the full-rate ones do** (242.2 against 241.6 in Poly4 PLAIN).
- **`modal_voicing<64>` and `configure`** cost 81.6 a sample over a 128-sample block, about 10,400 cycles a block.
- **NEON's reciprocal estimate with two Newton steps** costs 9.2 a lane, the bit-trick seed with three 12.5.

| Case | cycles per sample (n = 128) |
|---|---:|
| `fp_modal_16_mono` | 630.67 |
| `fp_modal_32_mono` | 1,247.36 |
| `fp_modal_64_mono` | 2,466.14 |
| `fp_modal_64_poly4` | 1,329.50 |
| `fp_modal_64_bank4` | 1,499.89 |
| `fp_modal_64_configure` | 81.56 |
| `fp_string_plain_mono_contiguous` | 368.09 |
| `fp_string_plain_mono_interleaved` | 406.44 |
| `fp_string_plain_poly4_contiguous` | 241.56 |
| `fp_string_plain_poly4_interleaved` | 282.64 |
| `fp_string_dispersion_mono_contiguous` | 518.19 |
| `fp_string_dispersion_mono_interleaved` | 599.68 |
| `fp_string_dispersion_poly4_contiguous` | 354.05 |
| `fp_string_dispersion_poly4_interleaved` | 405.46 |
| `fp_string_low_poly4` | 242.16 |
| `fp_reciprocal_hw_poly4` | 9.23 |
| `fp_reciprocal_portable_poly4` | 12.48 |

Controls: `calibration_loop` 32.03, `delay_feedback_chain_analog` 165.92, `delay_feedback_chain_digital` 12.38.

**Stack.** Measured with `-fstack-usage` at the device's flags of the time (clang, `-O2 -funsafe-math-optimizations`):
the deepest frame of `Poly<ModalBank<64>, 4>::render_block` is 1,168 bytes (14,600 before it stepped in place),
`Mono<ModalBank<64>>` 2,352 bytes (its 1.3 KB Block and 1 KB state copy), `Poly<String, 4>` 880 bytes. The program stack
is 32 KB.

## Macro primitives slice

The `macro` list (`DELUGE_DSP_BENCH_CASES=macro`, `src/deluge/bench/macro_cases.{h,cpp}`) times the Macro engine's
primitives (see [the architecture doc](dsp_next_component_architecture.md#macro-primitives-floatosc-floatshaping-floatfilter-floatenvelope-floatmath)),
every case under flush-to-zero over 128-sample blocks, configured once at setup at 110·(1 + l/4) Hz for lane l at
44.1 kHz:

- `fp_event_{saw,slope,shape,shape_sync,phase_sync,saw_notch}_{mono,poly4}`: `EventOscillator` in each mode, pw 0.3,
  waveshape 0.6, the master an octave under.
- `fp_fm_pair_{mono,poly4}`: `FmPair` at ratio 1:2.5, amount 2, feedback 0.3.
- `fp_quadrature_sine_poly4`: `QuadratureSine`, both outputs.
- `fp_harmonic24_{mono,poly4}`: `HarmonicBank<24>`, amplitudes 1/h; `fp_harmonic24_stride4`: the same voice as
  `Bank<HarmonicBankStride4<6>, 4, mix::Sum>`, per output sample. Read against `fp_harmonic24_mono`, it says which
  placement wins when one voice sounds; against `fp_harmonic24_poly4`, when four do.
- `fp_grainlet_poly4`, `fp_z_poly4`: formants at 800 Hz and 1.2 kHz.
- `fp_table_shaper_folder_poly4`: `TableShaper` into `Folder` (FOLD), the waveshaping chain.
- `fp_terrain_poly4`: `Terrain` at index 2.5 on two noise streams.
- `fp_lpg_vactrol_{mono,poly4}`: a LEVEL `Vactrol` on the noise's magnitude into a `LowPassGate` on the noise;
  `fp_lpg_vactrol_alone_{mono,poly4}` and `fp_lpg_gate_alone_{mono,poly4}` time each kernel on its own (the gate on a
  vactrol output rendered once in setup).
- `fp_svf_low_high_poly4`: `SvfLowHigh` at Q 8, both outputs.
- `fp_rsqrt_{hw,portable}_poly4`: 1/√x over four lanes, NEON's estimate with two Newton steps (the library's `rsqrt`)
  against the bit-trick seed with three, written in the bench only.

**Measured** on 2026-11-10 (763cb0d74, the bench's case state in SDRAM), medians of three runs of one image, n = 128,
cycles per sample (per channel-sample for Poly; per output sample for the stride bank); the runs agree to within 0.2
cycles. The second column is an image of the same commit with the case state in SRAM and the list's streams in SDRAM.
Mono cases and the controls read the same in both; Poly4 cases moved by up to 6%, and `fp_event_saw_poly4` by 36%:
the A9's 1 KB store-to-load alias ([Bench placement](#bench-placement)), which a voice's state will meet as arbitrarily in
the app.

| Case | cycles per sample (n = 128) | state in SRAM |
|---|---:|---:|
| `fp_event_saw_mono` | 121.40 | same |
| `fp_event_saw_poly4` | 53.08 | 38.91 |
| `fp_event_slope_mono` | 295.17 | same |
| `fp_event_slope_poly4` | 150.64 | 145.78 |
| `fp_event_shape_mono` | 346.89 | same |
| `fp_event_shape_poly4` | 168.87 | 159.98 |
| `fp_event_shape_sync_mono` | 466.93 | same |
| `fp_event_shape_sync_poly4` | 266.53 | 251.37 |
| `fp_event_phase_sync_mono` | 492.24 | same |
| `fp_event_phase_sync_poly4` | 269.71 | same |
| `fp_event_saw_notch_mono` | 298.37 | same |
| `fp_event_saw_notch_poly4` | 169.95 | 173.40 |
| `fp_fm_pair_mono` | 267.24 | same |
| `fp_fm_pair_poly4` | 102.89 | 98.16 |
| `fp_quadrature_sine_poly4` | 16.97 | same |
| `fp_harmonic24_mono` | 591.77 | same |
| `fp_harmonic24_poly4` | 263.55 | 271.37 |
| `fp_harmonic24_stride4` | 514.42 | same |
| `fp_grainlet_poly4` | 375.93 | 369.29 |
| `fp_z_poly4` | 510.68 | 493.26 |
| `fp_table_shaper_folder_poly4` | 119.12 | same |
| `fp_terrain_poly4` | 390.30 | same |
| `fp_lpg_vactrol_mono` | 257.91 | same |
| `fp_lpg_vactrol_poly4` | 102.90 | same |
| `fp_svf_low_high_poly4` | 31.86 | same |
| `fp_rsqrt_hw_poly4` | 11.23 | same |
| `fp_rsqrt_portable_poly4` | 16.24 | same |

Controls: `calibration_loop` 32.03, `delay_feedback_chain_analog` 165.94, `delay_feedback_chain_digital` 12.36.

- **For one voice, the harmonic bank across lanes is faster, though not by much:** 514 cycles a sample as
  `Bank<HarmonicBankStride4<6>, 4>` against 592 in `Mono` (13%); four voices in `Poly` cost 264 each.
- **Mono runs the VFP.** Every Mono case costs 1.75 to 2.6 times its Poly4 case per channel-sample
  (`fp_harmonic24_mono`: 435 instructions a sample, none NEON).
- **NEON's rsqrt estimate with two Newton steps** costs 11.2 a lane, the bit-trick seed with three 16.2.
- **The cost notes stay open.** `fp_terrain_poly4` (390 a voice) evaluates every terrain each sample, and no case
  times one terrain alone to set against it; `fp_svf_low_high_poly4` configures at setup only, so its two `tan_pi`
  per configure are outside the timed blocks. Each needs a case of its own.

### The low-pass gate's one lane

**Measured** on 2026-12-07 (the macro list built with `DELUGE_DSP_BENCH_ONLY=fp_lpg`), best of three or more
interleaved runs of each image, n = 128, cycles per sample (per channel-sample for Poly); the runs agree to within
0.3%. "Idle" is issue-empty cycles a sample.

| Case | before | after | change |
|---|---:|---:|---:|
| `fp_lpg_vactrol_mono` | 257.9 | 155.6 | −40% |
| `fp_lpg_vactrol_poly4` | 101.2 | 96.5 | −5% |
| `fp_lpg_vactrol_alone_mono` | 69.5 (idle 34) | 47.1 (idle 25) | −32% |
| `fp_lpg_vactrol_alone_poly4` | 32.7 | 28.1 | −14% |
| `fp_lpg_gate_alone_mono` | 188.3 (idle 122) | 108.3 | −42% |
| `fp_lpg_gate_alone_poly4` | 68.4 | 68.4 | — |

Every output is bit for bit what it was; the kernels' digests did not move.

- **One lane of a scalar float step stalls on its selects.** The VFP has no min, max or select, so each one is
  `vcmp`, `vmrs APSR_nzcv` (which waits for the compare) and a conditional move. The vactrol's step had six a sample,
  worth most of its 34 idle cycles. Two clamped a falling coefficient that is linear in (1 − s⁴), so clamping its
  two ends once a block in `coefficients()` holds it for every s; one ticked a trigger countdown LEVEL never reads.
- **And on `reciprocal` in one lane**, a VFP → NEON → VFP round trip: about 58 of the gate's 188 cycles. A VFP
  divide instead took the gate to 130, but gives other bits than the packed estimate, so a Mono lane would no longer
  equal its Poly lane.
- **Removing selects that only fill a wait saves nothing.** The gate's five input clamps, moved out of its step,
  cut 17 instructions a sample and 0 cycles: idle rose by as much, the step waiting on the reciprocal and the filter
  either way.
- **What paid is reordering one lane across samples** (`mono_block`, see
  [dsp_component_architecture.md](dsp_component_architecture.md)): the arithmetic that feeds the recurrence without
  depending on it (the gate's clamps, cutoff, tangent, reciprocal and bleed; the vactrol's input clamp) taken four
  samples a `Pack<f32, 4>` per 32-sample chunk, then the recurrence alone in scalar. The gate's recurrence is 20
  instructions a sample on a chain of about eight dependent multiplies and adds.
- **Hold the State and Block in locals inside a block loop.** Through the references the compiler could not rule out
  that the colour ramp's value and step alias, and loaded and stored them every sample: 120.5 cycles, 108.3 once in
  locals.
- **A one-step reciprocal** (VRECPE and one VRECPS, about 17 bits, 7.7e-6 relative) then saves 2.4 cycles for one
  voice and 3.5 a voice in Poly4, at an error of −110 dB against the two-step gate and 1.6e-6 against MI's. Not
  taken: it changes the digest for too little.
- **Poly4's gate stays at 68 cycles a channel-sample, 44 of them idle**, and is near what its arithmetic costs (next).

### NEON float op costs, and the Poly4 gate

**Measured** on 2026-12-07 with throwaway inline-asm cases (eight Q-register instructions a sample, in one register
chain or across eight independent registers), cycles per instruction; two runs agree exactly.

| Q-register op | latency (dependent) | throughput (independent) |
|---|---:|---:|
| `vmul.f32` | 4 | 2 |
| `vadd.f32` | 4 | 2 |
| `vrecpe.f32` | 4 | 2 |
| `vrecps.f32` | 9 | 2 |
| `vcgt.f32` | 4 | 2 |
| `vbsl` | 2 | 2 |

So `reciprocal` (VRECPE and two VRECPS steps, with their multiplies) has 30 cycles of latency, and every Q float op
holds the NEON issue for 2 cycles.

- **The Poly4 gate step is mostly issue, not waiting.** A two-pass Poly gate (each 16-frame chunk's taps taken for two
  frames at a time, then the two integrators frame by frame) was bit for bit `Poly<LowPassGate, 4>` and cost 66.8
  against 68.4. The PTM trace splits it: the taps loop 806 cycles per four frames (50.4 a channel-sample), the
  filter loop 248 (15.5). The taps loop's issue alone, from the table and the load and store costs above, is about
  615 of its 806 cycles: some 170 Q float ops at 2, 16 Q stores of the taps at 6.5, 19 reloads of constants that do
  not fit in the 16 Q registers, and the transposes. Overlapping chains can only take the remaining ~190, which bounds
  this design near 53 a channel-sample: not taken, for a Poly hook and asm barriers.
- **The compiler takes interleaved chains apart.** Two frames' taps written stage by stage (as `step_chains` writes
  the DX7's three) still came out one chain after the other, with spills. Only an empty `asm volatile` taking both
  chains' values (`"+w"`) at every stage, the reciprocal's steps included, held them interleaved. In `mono_block`'s
  pass that bought 4% (108.3 to 103.9 for one lane), also not taken.
- **A pass timed alone can be dead code.** The taps pass timed without the filter read 34, not 50: nothing read its
  taps, so the compiler deleted their stores and the arithmetic only the filter uses. Check the loop's instruction
  mix before trusting a part-timing.

## Layered-drum slice

The `layered_drum` list (`DELUGE_DSP_BENCH_CASES=layered_drum`, `src/deluge/bench/layered_drum_cases.{h,cpp}`) times
the layered drum's kernels (see
[the architecture doc](dsp_next_component_architecture.md#layered-drum-kernels-floatphysical-floatosc-floatmod-floatfilter-floatshaping)),
every case under flush-to-zero over 128-sample blocks, configured once at setup through the layered-drum voicing at
44.1 kHz,
lane l a step apart:

- `fp_feedback_comb_{mono,poly4}`, `fp_saturating_loop_{mono,poly4}`, `fp_bore_{mono,poly4}`: the resonators at
  DECAY 0.8, BODY 0.5, TUNE 0.6 + l/10, on the noise at −20 dB, over one SDRAM line buffer the cases share in turn.
- `fp_tzfm_{sine,saw}_{mono,poly4}`: `TzfmOscillator` at 110·(1 + l/4) Hz, FM depth A = 0.4, its modulator the noise.
- `fp_random_slope_poly4`: `RandomSlope` at MOD RATE 0.5 + l/10 on the noise.
- `fp_chamberlin_svf_{mono,poly4}`: `ChamberlinSvf` swept by the noise's magnitude, the LP filter in Mono and the HP,
  LP, BP and LP filters' gains in Poly.
- `fp_layered_drum_part_stage_poly4`: `Folder` PARABOLIC into `BitCrush` into `ClipDrive`, FOLD/BIT/DRIVE at 0.3 + l/10.
- `fp_envelope_offset_poly4`: `Envelope` running the layered drum's AD amp EG, each lane re-gated every block by
  `gate_on_at` at its own offset.

**Measured** on 2026-11-10 (4457970a6, the envelope's gates counted down only in a block where one is pending),
medians of three runs of one image, n = 128, cycles per sample (per channel-sample for Poly); the runs agree to within
1.0 cycle (`fp_tzfm_saw_mono`), the rest within 0.13. Instructions and NEON instructions per sample beside each.

| Case | cycles per sample (n = 128) | instructions | NEON |
|---|---:|---:|---:|
| `fp_feedback_comb_mono` | 117.61 | 92.5 | 0.0 |
| `fp_feedback_comb_poly4` | 91.42 | 35.7 | 21.1 |
| `fp_saturating_loop_mono` | 271.82 | 159.6 | 6.0 |
| `fp_saturating_loop_poly4` | 155.27 | 55.8 | 38.0 |
| `fp_bore_mono` | 333.74 | 301.3 | 0.0 |
| `fp_bore_poly4` | 340.28 | 123.0 | 76.3 |
| `fp_tzfm_sine_mono` | 124.19 | 66.5 | 0.0 |
| `fp_tzfm_sine_poly4` | 64.20 | 24.2 | 17.1 |
| `fp_tzfm_saw_mono` | 283.16 | 141.6 | 14.0 |
| `fp_tzfm_saw_poly4` | 130.23 | 38.4 | 29.3 |
| `fp_random_slope_poly4` | 34.56 | 16.4 | 10.8 |
| `fp_chamberlin_svf_mono` | 74.26 | 28.2 | 2.1 |
| `fp_chamberlin_svf_poly4` | 39.42 | 16.7 | 9.7 |
| `fp_layered_drum_part_stage_poly4` | 106.17 | 40.5 | 27.1 |
| `fp_envelope_offset_poly4` | 55.40 | 30.6 | 12.3 |

Controls: `calibration_loop` 32.02.

- **`Bore` gains nothing from four lanes:** 340 cycles a lane-sample in `Poly` against 334 in `Mono`. Its four rails
  are read by gathers lane by lane and written by a scalar loop each (`delay::write`), so the pack only adds the
  shuffling; `Poly` stalls on data 20.7 cycles a sample to `Mono`'s 1.3. A send resonator is `Mono` anyway; per voice,
  the interleaved layout, which writes by one scatter, is the one to try.
- **The saw costs 2.2 times the sine** (283 to 124 in `Mono`, 130 to 64 in `Poly4`): its band is chosen per sample by
  ten compares, and its two gathers read a table, where the sine is a polynomial.
- **The string against the tube:** comb and loop together cost 389 a sample in `Mono`, more than the tube's 334, and
  247 in `Poly4`, where the tube's 340 gains nothing.

### The envelope's offset gates

> **Superseded.** These figures are the one-pole envelope's, before the envelope of timed segments. That envelope
> takes the gates as run boundaries (`run_length` stops at a pending gate, `prepare_run` fires it), so its step is
> unchanged by them and a voice that never gates by offset pays nothing per sample. The figures below are kept for
> the record; `fp_envelope_offset_poly4` and the `float_voice` list are to be re-measured on the rig.

Adding `gate_on_at` and `gate_off_at` to `fp::Envelope` first cost every envelope about 20 cycles a sample, used or
not: each step counted two countdowns down, two VFP compares apiece. Counting them only in a block where one is
pending (`Envelope::prepare` sets a flag; `Vca` forwards it) recovers most of it. The `float_voice` list on 763cb0d74
(before the gates), with the gates counted every sample, and gated (4457970a6), medians of three runs each, cycles per
sample:

| Case | before | every sample | gated |
|---|---:|---:|---:|
| `fp_envelope_mono` | 26.52 | 50.53 | 32.08 |
| `fp_envelope_poly4` | 27.30 | 47.62 | 29.00 |
| `fp_envelope_sustain_poly4` | 23.52 | 43.67 | 24.63 |
| `fp_voice_blep_mono` | 95.98 | 129.08 | 117.14 |
| `fp_voice_blep_poly2` | 65.59 | 118.51 | 94.10 |
| `fp_voice_blep_poly4` | 55.08 | 77.80 | 60.19 |
| `fp_voice_blep_linked2` | 96.23 | 124.83 | 110.46 |
| `fp_voice_blep_sustain_mono` | 95.53 | 128.58 | 116.75 |
| `fp_voice_blep_sustain_poly4` | 50.82 | 73.13 | 55.35 |
| `fp_voice_table_poly4` | 63.14 | 81.59 | 69.91 |
| `fp_voice_ladder_mono` | 279.80 | 301.71 | 275.90 |
| `fp_voice_ladder_poly4` | 141.21 | 168.54 | 151.57 |

The envelope alone is within 1 to 6 cycles of before. A voice is not: up to 28 cycles more (`fp_voice_blep_poly2`),
more than its envelope's own share (the Mono ladder voice is 4 cycles faster). It is not placement: a pre-gate
envelope built into this commit's image, the same case layout, measures within 0.25 cycles of 763cb0d74 (bar
`fp_voice_ladder_poly4`, 1.2), so the residue is the gated envelope. Nor is it the countdowns' work: a host probe
counts no pass through them. It is code generation: the Mono BLEP voice runs 1.1 more instructions a sample but stalls
19 cycles more, the poly2 voice runs 16 more a channel-sample. Open, in TODO.md.

## Analog-drum slice

The `analog_drum` list (`DELUGE_DSP_BENCH_CASES=analog_drum`, `src/deluge/bench/analog_drum_cases.{h,cpp}`) times the
analog drum kernels (see [the architecture doc](dsp_next_component_architecture.md#analog-drum-kernels-fixed)) over
128-sample blocks, each configured once at setup through the analog-drum voicing at 44.1 kHz with MI's word, as the
voicing ships, at the middle knobs. No kernel is lane-packable, so every case is `Mono` or an assembled drum; the triggered cases
retrigger every eight blocks on the block's first sample.

- `fixed_strike`: the bass drum's delayed negative pulse with the pedestal, retriggered.
- `fixed_chamberlin_svf_band1`: the bass drum's resonator (BAND, punch) on full-scale noise.
- `fixed_chamberlin_svf_high2_punch`: the hat's coloration (HIGH, two passes) with full punch, on the same noise.
- `fixed_square_cluster6`: the hat's six squares.
- `fixed_leaky_integrator`: the bass drum's tone filter on the noise.
- `fixed_expo_decay`: the FM drum's amplitude envelope, retriggered.
- `analog_bass_drum`, `analog_snare_drum`, `analog_hat`, `analog_fm_drum`: the four drums assembled from the kernels
  (`bench/analog_drums.h`); the snare and FM drum read the noise. At the middle knobs the FM drum's noise and overdrive
  are off; `analog_fm_drum_overdrive` (fourth knob 16384) and `analog_fm_drum_noise` (49152) time those paths.

**Not yet measured.** The image builds (`DELUGE_DSP_BENCH_CASES=analog_drum`), and the list runs under the bench runner's
spec on host and ARM/qemu; no rig was attached when the list was written. Run `tools/dsp_bench.py` on the A9 rig and
record the medians of three runs here, with the commit and date.

## Float instrument shell

The `float_instrument` bench list times the float instrument (`modern::instrument::Instrument` over the warp row) one block at a time
with 1 and 4 notes of the `float_pool_warp` list's PLAIN sound, through CLAP's ABI (`Hosted` → `clap_plugin_t` → the
adapter) and directly, beside the bare warp pool with 1 and 4 parts, all in one image. Cycles per voice-sample at
n = 128, three runs on the rig (2026-12-02, spread within ±0.5):

| case | cycles | over the pool |
|---|---|---|
| `fp_pool_warp_1` | 645.03 | — |
| `fp_instrument_warp_1` (CLAP) | 677.32 | +32.3 (+5.0 %) |
| `fp_pool_warp_4` | 271.14 | — |
| `fp_instrument_direct_4` | 314.58 | +43.4 (+16.0 %) |
| `fp_instrument_warp_4` (CLAP) | 315.92 | +44.8 (+16.5 %) |

The **boundary** (CLAP's ABI and the adapter: the block's process call, its event list and the split into pieces) costs
1.3 cycles per voice-sample with four voices, about 690 cycles a 128-sample block: negligible. The **shell** cost
43 cycles per voice-sample at four voices, most of it the mixdown, which read each part's samples one at a time through
the pool's lane addressing.

**With the mix in the fused loop** (`VoicePool::render_into`, "The fused bank render"; medians of three rounds
alternating with the image before, 2026-12-02):

| case | cycles | over the pool |
|---|---|---|
| `fp_pool_warp_1` | 619.11 | — |
| `fp_instrument_warp_1` (CLAP) | 657.10 | +38.0 (+6.1 %) |
| `fp_pool_warp_4` | 272.76 | — |
| `fp_instrument_direct_4` | 280.24 | +7.5 (+2.7 %) |
| `fp_instrument_warp_4` (CLAP) | 281.76 | +9.0 (+3.3 %) |

At four voices the shell is a fifth of what it was; what is left is each part's controls (the warp row's pitch, a
note lookup and the stage blocks, per block). At one voice it is the block's fixed work (events, the note map, the
layer's values) spread over one part. The bare pool's figures differ from its own list's by image layout (±3 %).

The pool's runtime capacity costs nothing measurable: `float_pool_warp`'s pool cases at the commit before it
(`79be6d12f`) and after it, alternated three times each, differ by −1.5 % to +1.4 % case by case, both signs.

**Room.** A float bench image fits on-chip RAM because a DSP bench build places the engine's largest statics (its
reverb, 131 KB, and the stretchers' tail buffers, 16 KB) in SDRAM: the bench runs its list at boot and parks, never
rendering through the engine (the reverb list, which times the engine's own reverb, keeps it on-chip). The CLAP
adapter's float formatting (`std::to_chars` / `from_chars` on floats, about 90 KB of tables and code) is gone: its
text and saved values use whole-number arithmetic.

## The slot chain (F3a-1)

The float_instrument list against `next` (f04228060), three interleaved rounds, ±half the range; cycles per
voice-sample (four voices). Both images skip `delay_feedback_chain`, and both are built with the bench image's app
left out (a bench image runs the bench and parks, so `cfg(dsp_bench)` starts no app task and the link drops the app):
without that neither side fits on-chip RAM (HEAD was 90 KB over, `next` 17 KB). The slot chain's code is about 73 KB
of the linked image: the four kinds about 50 KB before the link drops anything (each its own CLAP adapter and state
code), the instrument's slot code for each host type about 34 KB, `SlotChain` 12 KB.

| case | n | `next` | HEAD |
|---|---|---:|---:|
| fp_instrument_direct_4 | 32 / 64 / 128 | 452.6 / 351.8 / 300.8 | 472.8 / 365.2 / 309.0 |
| fp_instrument_direct_4_matrix | 32 / 64 / 128 | 492.7 / 372.5 / 311.3 | 516.4 / 387.5 / 320.9 |
| fp_instrument_direct_4_envelopes | 32 / 64 / 128 | 558.7 / 405.7 / 326.9 | 583.4 / 421.8 / 336.7 |
| fp_instrument_warp_4 (CLAP) | 32 / 64 / 128 | 472.3 / 361.0 / 305.5 | 479.6 / 367.4 / 309.4 |
| fp_instrument_direct_4_svf_fused | 32 / 64 / 128 | — | 522.4 / 407.2 / 347.1 |
| fp_instrument_direct_4_svf_slot | 32 / 64 / 128 | — | 548.7 / 423.3 / 357.1 |
| fp_instrument_direct_4_string_slot | 32 / 64 / 128 | — | 639.1 / 512.3 / 444.5 |
| fp_instrument_direct_4_modal_slot | 32 / 64 / 128 | — | 1343.2 / 1099.7 / 975.3 |

Every spread is under 1.2 cycles. What follows:

- **The boundary is cheap.** An SVF slot against the same SVF run by hand on the output costs 10.0 cycles a
  voice-sample at a 128 block (40 a frame for the layer), 26.3 at 32: about 2.6 k cycles a block (the slot program, the
  event list, one C-ABI call) and about 19 a frame (the layer buffer's clear and add). No internal direct-call path is
  needed.
- **The modal kind, sped up** (`fp::ModalResonator`, 2026-12-04, against `next` c235e2b02, three rounds): four lanes of
  16 modes rendered modes outer and the block inner, so a group's state stays in registers, and a glide voiced once a
  block, each mode's g and k moving linearly across it and its terms the SVF's for them (one reciprocal a group-sample:
  terms blended linearly between two pitches would be no SVF, and damped a ringing mode by up to 39 dB on a fifth).
  Cycles per sample: the resonator 1,144 / 1,031 / 975 at 32 / 64 / 128 (`Mono<ModalBank<64>>` 3,188 / 2,732 / 2,504;
  `Bank<ModalBank<16>, 4>` 1,669 / 1,563 / 1,510), gliding every block 2,789 / 2,350 / 2,131 (the re-voicing every
  16-sample run it replaced measured 4,714 in the spike). In the instrument, the
  modal slot costs the layer about 1,178 cycles a frame at a 128 block (2,664 before) and 1,521 at 32 (3,471): 2.3×.
  Two groups of four interleaved for latency were slower (1,318 against 986): they spill. At fixed settings the
  output is `Bank<ModalBank<16>, 4>`'s bit for bit, within 1e-5 of the peak of `Mono<ModalBank<64>>`'s. A resonator
  is about 8.2 KB (the `Mono` was about 3.3 KB): 4 KB of it the per-sample lane sums for a 128-sample block.
- **The kinds are dearer than first guessed**, per frame of the layer: the SVF 152 cycles (stereo, one lane each of a
  `Pack<f32, 2>`, the coefficients ramped per sample), the string 541, the 64-mode modal bank 2664 (a `Mono`, not a
  bank of lanes). The kinds' `cost_per_sample` now give these; the ladder's is scaled from the SVF's until measured.
- **Open: the plain cases are 2.7–4.8% slower with no slot**, though their output is bit for bit `next`'s; the gap
  grows with the block (about 2 k cycles a block and 17 a frame), and the warp cases through CLAP move 0.1–1.8%. The
  pool's code is in on-chip SRAM in both images. The new per-block work (the note sources, the slot program's
  bookkeeping) does not account for a per-frame cost; code placement is untested because the placement controls were
  skipped to fit.


ARMv7's `vmla.f32` (NEON q and d forms, and the VFP scalar form) multiplies and then adds, rounding after each, so it
gives the same result as `a + b·c` written out.

**The compiler already emits it.** LLVM's ARM backend treats VMLA as two roundings, not a fused operation, so the fp
pragmas (`contract(off)`) do not stop it: it forms `vmla.f32` from a multiply and an add where its Cortex-A9 cost
model expects a gain, and avoids it at the VMLx hazards. A `DELUGE_DSP_BENCH_CASES=physical` image (2026-11-10) has 81,
37 of them on q registers, among them `Poly<String, 4>::render_block` and `Poly<ModalBank<64>, 4>::render_block`.

**Parity holds, under qemu and on the A9.** `tests/unit/dsp/arm/vmla_parity_spec.cpp` runs the three forms (inline
asm, so the compiler cannot substitute) against `a + b·c` under the device's FPSCR (round to nearest, flush-to-zero,
default NaN): every combination of ±0, ±denormal, ±1, ±max, ±inf, NaN and products at the overflow and flush edges,
then 4·10^6 seeded random triples per form (1.6·10^7 lane triples for q), half of them chosen so the sum cancels. The
spec's reference compiles to `vmul` + `vadd` at its tree's flags; no mismatch under qemu. The same check ran on the
rig from the bench hook (2026-11-10, a throwaway build), its reference written as `vmul.f32` and `vadd.f32` in asm,
since at the device's flags the compiler made `a + b·c` itself a `vmla`: no mismatch in 28,012,288 comparisons. So the
compiler's `vmla` keeps device output equal, bit for bit, to the host's.

**Not forced.** `mul_add`'s unfused path stays `a + (b * c)`, which the compiler turns into `vmla` where it judges it
pays; forcing `vmla` everywhere through inline asm would overrule that choice and hide the operation from the
scheduler, and is not measured.

## The sympathetic strings slot (2026-12-08)

`deluge.fx.sympathetic` timed alone (the physical list's `fp_sympathetic` and `fp_sympathetic_glide`): the kind at
its defaults over the noise stream, a stereo block in place, its eight lines in SDRAM (its Large placement), its
scratch on-chip; the glide case moves the root a semitone every block, so every string glides. The `float_instrument`
image, where the other slot kinds were measured, no longer links: it overflows on-chip RAM by 58 KB even with only the
direct-4 slot cases. Cycles a frame, three rounds, every spread under 2.5 cycles (captures
`.superpowers/estate/symp-bench/`):

| case | n | first build | as built |
|---|---|---:|---:|
| `fp_sympathetic` | 32 / 64 / 128 | 857.8 / 672.0 / 579.6 | 657.4 / 491.8 / 406.9 |
| `fp_sympathetic_glide` | 32 / 64 / 128 | 1029.3 / 819.5 / 717.0 | 827.5 / 637.1 / 544.2 |
| 8 × `fp_fir_lines_sdram_4` / 4 | 32 / 64 / 128 | 485.2 / 341.7 / 269.0 | — |

- **The first build** spent ~215 cycles a frame beyond its strings in scalar loops (the drive, eight sums, two soft
  clips a frame) and 16 libm `exp2f` a block (each string's pitch and loop gain). As built, the drive, the sums and
  the soft-clipped mix run four frames a pack, the first string of each side renders straight into its sum, and the
  pitches and gains come four strings a pack from `fp::exp2_fast`.
- **What is left** at 128 is the strings (~269, eight of `FirString` at ~33 each) and ~138 of mixing, the two peak
  scans (the input's and `settle`'s) and the per-block voicing. The ~10.7 k cycles a block that the n = 32 figures
  carry are mostly `FirString`'s own per-render setup (~1.15 k a string, as the FIR-line cases show).
- **A glide** adds ~137 a frame: `FirString`'s gliding loop, in every string at once.
- **The budget's figure:** `cost_per_sample()` is 410, the held cost at a 128 block, as the string slot's 540 was set
  from its held case. A root cabled from `LowestHeldNote` glides only on the blocks the note changes.
- **Against the design's ~220:** that figure was the spike's strings alone; the strings are ~269 in SDRAM.

## Wavetable FM

The Wavetable FM engine row (`docs/superpowers/specs/2026-12-04-wavetable-fm-engine-design.md`) publishes 140 params,
each a matrix destination, so the float instrument's caps rose: `kMaxRowParams` 32 → 144, `mf::kMaxDestinations`
64 → 176. A slot chain keeps its own cap, `kMaxSlotDestinations` = 64, and the validation programs (the codec's, the
state check's) compile out of line in `layer_compiles`: with the wider program held inline, `ClapPlugin::decode`
reserved 9,204 B and `compile_slots` 9,076 B of stack, past the placement check's 8,192 B. A program is now 5,124 B;
the warp instrument (`Instrument<TestHost, WarpRow>`, host build) 372,416 B.

The per-block work walks the row's and the program's counts, not the caps: the part pass's destinations, the bank's
`modulated` and `row` arrays (no longer value-initialised each block) and the evaluator's mod-space array. The
`float_instrument` list before (77ab29c63) and after, three rounds each, interleaved, 2026-12-04, cycles per
voice-sample at n = 128 (medians; captures `.superpowers/estate/bench/wfm-caps-{before,after}/`):

| case | before | after | |
|---|---:|---:|---:|
| `fp_instrument_warp_1` | 699.80 | 697.81 | −0.28 % |
| `fp_instrument_warp_4` | 310.96 | 310.71 | −0.08 % |
| `fp_instrument_direct_4` | 306.70 | 308.21 | +0.49 % |
| `fp_instrument_direct_4_matrix` | 319.61 | 320.41 | +0.25 % |
| `fp_instrument_direct_4_envelopes` | 335.01 | 334.77 | −0.07 % |
| `fp_instrument_direct_4_svf_slot` | 356.25 | 357.50 | +0.35 % |
| `fp_instrument_direct_4_string_slot` | 442.34 | 443.88 | +0.35 % |
| `fp_instrument_direct_4_modal_slot` | 602.51 | 602.20 | −0.05 % |
| control `delay_feedback_chain_digital` | 12.36 | 12.45 | +0.73 % |

At n = 32 the cases moved −0.6 … +1.4 % and the unchanged digital control +1.77 %: placement.

### The probe: schedule and chunk (T7)

The `wfm` list times `WfmStage::render_block` over 1, 2 and 4 parts for six recipes (`WfmCase`,
`src/deluge/bench/wfm_cases.cpp`), under the split schedule (op-major outside feedback loops, per sample inside) and
the single loop (every operator per sample). Two images, `WfmStage::kChunk` = 16 and 32 output samples
(`DELUGE_WFM_CHUNK`), three rounds each, interleaved, 2026-12-04, cycles per voice-sample at n = 128 (medians, every
spread under 1 % but `wfm_posmod_split_1` at chunk 32, 4.8 %; captures `.superpowers/estate/bench/wfm-probe/`):

| recipe | split 1 | split 2 | split 4 | single 4 | split 4, chunk 32 | single 4, chunk 32 |
|---|---:|---:|---:|---:|---:|---:|
| `additive` (6 ops, no cells, 1×; ops 2, 4, 6 tables) | 1,166.91 | 773.80 | 494.51 | 511.10 | 493.75 | 509.43 |
| `stack` (1 → 2 → … → 6, op 6 a table) | 2,396.31 | 1,523.77 | 927.80 | 952.87 | 919.49 | 946.85 |
| `fb2` (1 ↔ 2 loop, chain of four) | 2,709.25 | 1,781.71 | 1,147.21 | 1,163.67 | 1,153.41 | 1,177.77 |
| `fb_all` (all six in a loop) | 2,834.30 | 1,829.37 | 1,127.67 | 1,128.33 | 1,142.63 | 1,143.66 |
| `posfb` (position feedback on 2 tables, 4 ops) | 2,020.39 | 1,381.07 | 824.70 | 843.86 | 828.74 | 851.75 |
| `posmod` (4 sines into 2 tables' positions) | 2,690.90 | 1,888.35 | 1,403.78 | 1,433.01 | 1,399.46 | 1,428.42 |
| sum at 4 parts | | | 5,925.7 | 6,032.8 | 5,937.5 | 6,057.9 |

Controls in both images: `calibration_loop` 32.02 / 32.03, `delay_feedback_chain_analog` 165.88, digital 12.35 /
12.36.

**Decision (2026-12-04):** the split schedule (lower at 4 parts on five of six recipes, equal on `fb_all`, 1.8 % lower
summed) and chunk 16 (within 0.2 % of 32 summed; the smaller scratch). Both were already the defaults.

- **The schedule matters little; the per-sample work does.** Six held flat reads at 1× (`additive`) cost 494 per
  voice-sample at 4 parts, about 82 an operator against the bare read's 36 (T2b): the stage's one generic per-sample
  function (`render_sample`, the input loop, the read's shape and position branches, the envelope glide, all per
  sample) is the cost, not the reads. Specialising it (an operator's input count and its read path as template
  arguments, per the design's §5.1) is the next lever, ahead of the two-bank interleave.
- **A full patch** (`stack`, `fb2`, `fb_all`, `posmod`) costs 930 – 1,400 per voice-sample at 4 parts: about six to
  nine voices on the A9 at 44.1 kHz, the design's first estimate rather than its hope.
- **Mono costs 2.2 – 2.4 × Poly4 per voice** (`split_1` against `split_4`), past the design's 1.8 × trigger for samples
  in lanes.

The `wfm` list was then cut to the probe's recipes at 1 and 4 parts (the figures above stand) to make room for the pool's.

### The pool's costs (T10)

The Wavetable FM voice (operators, SVF, amplifier) through `audio::pool::VoicePool` held at 1, 2 and 4 parts
(`WfmPoolCase`): each recipe adds one thing over the one before, so the bank cost tables are differences. `wfm` list,
one image (chunk 16), three rounds, 2026-12-04, cycles per voice-sample at n = 128 (medians, spreads under 0.2 %;
captures `.superpowers/estate/bench/wfm-pool/`):

| case | 1 part | 2 parts | 4 parts |
|---|---:|---:|---:|
| `fp_pool_wfm_base` (one sine heard, 1×) | 285.21 | 185.19 | 143.35 |
| `fp_pool_wfm_held2` (and a wavetable operator holding its frame, 1×) | 497.62 | 323.43 | 222.33 |
| `fp_pool_wfm_fm2` (two sines, 2 into 1, 2×) | 892.00 | 546.18 | 365.87 |
| `fp_pool_wfm_fm3` (and a third, 3 into 2, 2×) | 1,273.89 | 790.28 | 517.50 |
| `fp_pool_wfm_moving3` (fm3, operator 1 a wavetable whose position 3 moves) | 1,524.93 | 1,016.62 | 640.53 |

The tables (`audio::pool::kWfm*Costs`, cycles per sample of one bank): base 1× (base − (held2 − base)) 72.80 / 93.90 /
257.48; base 2× (fm2 − 2 · op) 128.22 / 115.96 / 257.48 (Poly4's difference, 250.44, came under the 1× base: taken as
the 1× base); a held operator at 1× (held2 − base) 212.41 / 276.48 / 315.92; an operator at 2× (fm3 − fm2) 381.89 /
488.20 / 606.52; a moving operator at 2× (moving3 − fm3 + op) 632.93 / 940.88 / 1,098.64. They give fm3 at 4 parts
2,077 against the measured 2,070, and moving3 2,569 against 2,562.

- **A full patch** (six operators receiving at 2×, none moving) books 257 + 6 × 607 ≈ 3,900 cycles a Poly4 bank:
  about 975 a voice-sample, nine voices if the A9 (about 9,070 cycles a sample at 44.1 kHz) had nothing else to do;
  with two moving operators, about seven.
- **The design's follow-on triggers both fired.** The feedback cases sit at 53 – 56 % issue-empty at 4 parts
  (`wfm_fb2_split_4` 55.9 %, `wfm_fb_all_split_4` 53.0 %), past the 50 % trigger for the two-bank interleave; Mono costs
  2.4 × Poly4 per voice (`fm3`, and 2.36 × on `fb2`), past the 1.8 × trigger for samples in lanes. Ahead of both, the
  stage's generic per-sample function (the probe above) is the larger lever.

### The stage's loops, specialised

At the device's flags (`-mllvm=-inline-threshold=5`) the stage's per-sample path stayed out of line: every
operator-sample called `render_sample` (saving nine core and four NEON registers), `read`, and per input
`Chunk::level_of` and `Chunk::back`, each reloading the block's values through the chunk. Each fix below is its own
image, measured against the one before, three rounds each, interleaved; every one bit-exact against the scalar
reference (`wfm_voice_spec`). Captures `.superpowers/estate/bench/wfm-opt/`.

| fix | what | against the one before |
|---|---|---|
| A | the SINE operator's band start a constant (it is a loop, `band_offset`) | ±1 %: the image's LTO had folded it |
| B | the per-sample path `[[gnu::always_inline]]` | −11 … −26 % everywhere |
| C | an op-major operator's loop by read path and input count, its constants in locals, the chunk's run structs prepared per chunk | **reverted**: Poly4 +7 … +43 % (4.8 KB of run structs zeroed a chunk; stores through `V*` aliasing the structs' `V` members, so every constant reloaded each sample) |
| C′ | the same with no per-chunk structs: locals in `run_op`, the output through a `__restrict` pointer | −16 … −52 % on op-major operators; loops unchanged |
| D | a loop's members' constants in locals, by member count (1 – 6); the per-sample path gone | −2 … −13 % (loops most) |
| E | an operator's inputs as two sums (phase, position), each source at a fixed offset | **reverted**: +2 … +21 % (the larger state) |
| F | the SINE read as a degree-9 polynomial in NEON (no gather) | **reverted**: Poly4 +2 … +12 %, Mono +18 … +45 % (the scalar VFP's polynomial is slower than the table) |

From before A to after D, cycles per voice-sample at n = 128:

| case | before | after | |
|---|---:|---:|---:|
| `wfm_additive_split_1` / `_4` | 1,168.19 / 498.28 | 422.22 / 282.55 | −64 % / −43 % |
| `wfm_stack_split_1` / `_4` | 2,395.40 / 936.60 | 1,132.92 / 605.43 | −53 % / −35 % |
| `wfm_fb2_split_1` / `_4` | 2,729.91 / 1,156.38 | 1,550.50 / 895.96 | −43 % / −23 % |
| `wfm_fb_all_split_1` / `_4` | 2,870.65 / 1,142.66 | 1,905.33 / 912.29 | −34 % / −20 % |
| `wfm_posfb_split_1` / `_4` | 2,023.53 / 826.32 | 1,224.59 / 575.93 | −39 % / −30 % |
| `wfm_posmod_split_1` / `_4` | 2,691.20 / 1,409.15 | 1,294.72 / 985.66 | −52 % / −30 % |
| `fp_pool_wfm_fm3_1` / `_4` | 1,274.86 / 516.98 | 622.33 / 329.76 | −51 % / −36 % |

The cost tables follow (`kWfm*Costs`, from nine rounds of the D image, as before by differences): base 1× 87.42 /
104.78 / 223.12; base 2× 97.99 / 104.78 / 223.12 (Poly2's and Poly4's 2× differences came under the 1× base: taken as
it); a held operator 80.30 / 135.22 / 186.08; an operator at 2× 174.78 / 283.70 / 382.68; a moving operator 399.94 /
588.28 / 846.68. They book fm3 at 4 parts 1,371 against the measured 1,319 and moving3 1,835 against 1,783 (3 – 4 %
over). A full patch (six operators at 2×) now books about 2,520 cycles a Poly4 bank, 630 a voice-sample: about
fourteen voices if the A9 had nothing else to do, against nine before.

- **Feedback loops at 4 parts gained least** (−20 % for `fb_all`): every member waits on the one before it each
  sample. The two-bank interleave (the design's §5.1) is still their lever; issue-empty is 52 – 57 % on the pool's 2×
  recipes.
- **The SINE read's gather** (eight scalar loads and four NEON → core moves per four lanes) is the larger part of a
  sine operator's read; the polynomial does not beat it on this core.

**Samples in lanes for one voice (G).** A Mono bank's operator outside any loop reads only rendered buffers (it has no
self input), so its samples are independent: `run_lanes` renders four consecutive samples a `Pack<f32, 4>` (lane j's
phase the phase plus j increments, exact as the u32 sum wraps; its envelope index fi + j), each lane the one-voice
step's arithmetic, bit-exact. Against D, three rounds each, interleaved, n = 128: Mono −3 … −29 % (`wfm_stack_split_1`
1,132.66 → 806.38, `wfm_posmod_split_1` 1,293.30 → 948.97, `fp_pool_wfm_fm3_1` 621.85 → 496.83,
`fp_pool_wfm_moving3_1` 847.32 → 628.28; loops alone, `wfm_fb_all_split_1`, −5.6 %), Poly2 and Poly4 unchanged. Mono
now costs 1.3 – 1.5 × Poly4 per voice (was 1.9 – 2.4 ×), under the design's 1.8 × trigger. The Mono column of the cost
tables follows: base 1× 90.12, base 2× 138.78, a held operator 72.98, an operator at 2× 119.35, a moving operator
250.80 (fm3 at 1 part 496.8 against the measured 496.83).

**Two banks' loops interleaved (H, reverted).** A `render_pair` rendered two Poly4 banks' feedback loops member by
member, each bank's step followed by the other's (the design's two-bank interleave), measured before any pool change
on 8 parts (`wfm_*_seq_8` against `wfm_*_pair_8`), three rounds, n = 128: `fb_all` 986.10 → 1,093.72 (+11 %), `fb2`
926.27 → 998.34 (+8 %), the loop-free `stack` 590.86 → 610.32 (+3 %), issue-empty higher in each. The A9 issues in
order: two chains overlap only where their instructions interleave, and the compiler schedules each member's step as
its own block, so the pair adds only the second loop's live state (its six members' locals spilled, and the frame of
`run_loop2` past 8 KB until the carried levels were read from the chunk, which itself cost Mono loops 7 – 17 %). An
interleave would have to be at the instruction level (one step body over both banks' values), which the stage's
structure does not give.

## Per-voice lines

The float pool's per-voice delay lines (`src/instruments/modern/audio/pool/stage.cppm`, `has_lines`;
`docs/dev/synth_l1_engine_architecture.md`, "Per-voice lines"), measured on the rig on 2026-12-07 (the `physical` list,
three rounds agreeing within 0.4 %, sanity passed, n = 128).

**Where the lines live.** `fp_fir_lines_{sram,sdram}_{1,4,16}`: N held FIR strings, each over its own line, the same
arrays in on-chip SRAM and in SDRAM. Cycles a sample of all N:

| Voices | SRAM | SDRAM | SDRAM, before the kernel's prefetch |
|---|---:|---:|---:|
| 1 | 33.3 | 33.3 | 32.6 (SRAM 32.5) |
| 4 | 134.3 | 135.2 | 138.8 (SRAM 132.9) |
| 16 | 542.5 | 571.8 (+5.4 %) | 603.0 (+11.8 %) |

- At 16 voices the lines (131 KB) outgrow the L1, and every voice refills about 36 lines a block: about 4.5 a sample.
  From SDRAM each costs about four times as long. Writes cause about 45 % of the refills: write-allocate fetches each
  line before the string overwrites it.
- The kernel prefetches its read and write streams 64 bytes ahead each group, which cuts the refills to 1.2 a sample.
  That costs one voice 0.5 cycles a sample.
- The L2 controller (an L2C-310 r3p2; A9 r3p0) boots with its data and instruction prefetch on at offset 0. No
  setting helps: double linefill and the A9's L2 hint move this case by at most 0.6 %, and an offset of 7 costs 2 %.
  The figures are in `.superpowers/estate/l2pf/`.
- Staggering consecutive lines by a cache line removes about 10 % of the refills, a 0.3 % gain. The pool strides its
  slots that way anyway.
- So the lines are memory class R: `RENDER` placement, spilled whole to SDRAM, and counted.

**The resonator voice through the pool.** `fp_pool_resonator[_glide]_{1,2,4}`: ResonatorRow's chain (the resonator
stage, the shaper at NONE, the SVF and amp), a burst-struck string per part at the engine's defaults (a 2 s decay, the
pickup at 0.3), lines in on-chip SRAM. Cycles a voice-sample (the pickup off, before it: 75.1 / 61.3 / 57.0 held,
92.5 / 77.5 / 73.2 gliding):

| Parts | Held | Gliding (vibrato every block) |
|---|---:|---:|
| 1 | 91.0 | 108.1 |
| 2 | 76.3 | 92.5 |
| 4 | 72.5 | 88.6 |

- **The pickup and the decay cost about 15.5 cycles a voice-sample.** The pickup's post-pass is about ten quad NEON
  operations every four samples (two cycles each on the A9's 64-bit datapath) plus its loads. Per part per block it
  adds a `sinf`, two divides, and the decay's `exp2f`. Its first form moved a scalar into the vector unit every group
  (the unwritten-memory mask's ages) and cost about 21: masking only while the line fills, with the ages stepping as a
  vector, took 7.5 off. Its level and fade fixes and the crossfade of a position change (only in a block where the
  position moved) added about 2 back. Position 0 or 1 skips it: an inline test in `render`, no call.
- The string's lines cases, which play no pickup, are within 0.3 % of before (1 to 16 voices).

- The engine books the gliding figures (`kResonatorCosts`, less `kToneChainCosts`).
- One voice pays for a lone voice's transposeless render and a Mono bank's overheads. Four share the bank's
  per-block work, at about 4 cycles a voice-sample for the Poly4 transpose.
- Against the spike's figures (FIR string 24.4 held, 42.4 gliding, burst 9.0), the rest is the SVF and amp and the
  pool. That is about a sixth of a warp voice.

**The Modal resonator through the pool.** `fp_pool_resonator_modal[_glide]_{1,2,4}` (the `resonator` list, which
also holds the String cases, so both kinds are measured in one image): a mallet-struck 16-mode voice per part at the
engine's defaults (marimba, a 2 s decay, character 0.5, position 0.3), its state in on-chip SRAM. Cycles a
voice-sample, with String's gliding figures from the same image beside them:

| Parts | Held | Gliding | String, gliding |
|---|---:|---:|---:|
| 1 | 255.1 | 320.8 | 106.3 |
| 2 | 222.5 | 280.1 | 91.3 |
| 4 | 208.5 | 262.1 | 87.1 |

- A Modal voice costs about three String voices. The 16 modes alone cost 236 cycles a sample in the spike, and the
  pool, the exciter, the voicing and the tone stages add the rest.
- Gliding adds about 55–65 cycles: each group's poles turn by a complex step every sample (the spike measured the
  same ratio). A group takes the plain loop at its new pole unless its pitch moves over 0.1 % in a block: a held
  note, a vibrato under that, or a moving decay, material or Q. The step's magnitude, a hair off its target in
  float, would otherwise compound into extra decay.
- The pole's b = g·√(4 − k²)/c0 (exact, in place of √(r² − a²), which cancelled for low modes) made a held voice
  about 6 cycles cheaper.
- The engine books the gliding figures (`kResonatorModalCosts`, less `kToneChainCosts`). String's table was re-set
  from this image too: its figures moved about 1.5 % with the image's layout.

**The Bowed resonator through the pool.** `fp_pool_resonator_bowed[_glide]_{1,2,4}` (the `resonator` list): a
bowed string per part played by the Bow at the engine's defaults (its attack still rising, which costs nothing per
sample), both lines in on-chip
SRAM. Cycles a voice-sample:

| Parts | Held | Gliding |
|---|---:|---:|
| 1 | 111.4 | 132.7 |
| 2 | 97.0 | 118.5 |
| 4 | 93.8 | 115.0 |

- A Bowed voice costs about 1.25 String voices. The spike's junction alone was 44.5 cycles a sample, and the pool, the
  glide's tap rebuilds, the masking test and the tone stages add the rest.
- The engine books the gliding figures (`kResonatorBowedCosts`, less `kToneChainCosts`). String's and Modal's tables
  were re-set from the same image (both moved under 1 %).

**The Body resonator through the pool.** `fp_pool_resonator_body[_glide]_{1,2,4}` (the `resonator` list): a
mallet-struck body per part at the engine's defaults (structure 0.4, character 0.5, position 0.3), its four lines in
on-chip SRAM. Cycles a voice-sample:

| Parts | Held | Gliding |
|---|---:|---:|
| 1 | 209.3 | 299.9 |
| 2 | 199.3 | 289.7 |
| 4 | 199.8 | 290.0 |

- A held Body voice costs about two String voices. The spike's network alone was 104 cycles a sample. The rotating
  mix's multiplies, the ramped taps (eight vectors a group), the pool and the tone stages add the rest.
- **Gliding adds about 90.** A glide rebuilds the four lines' taps every 8 samples. The first form took eight libm
  `exp2` a rebuild and cost 158 more (373 gliding); the ratios and gains through `modes::exp2_fast` a pack at a time
  took 68 off. What remains is the rebuild's per-line convolution and its scalar/vector moves (untraced).
- These figures come from the cases with each part's lines in a slot of their own: the first runs used String's
  stride, half Body's line, so the parts' lines overlapped (the review's finding). The fix and the view's dropped
  extra tap rebuild moved them by under 3 %.
- The engine books the gliding figures (`kResonatorBodyCosts`, less `kToneChainCosts`). String's, Modal's and Bowed's
  tables were re-set from the same image (all within 1 %).

## Pool stages: shaper and filter/amp

The `float_pool_stages` list (`DELUGE_DSP_BENCH_CASES=float_pool_stages`, `FloatTonePoolCase` in
`src/deluge/bench/float_pool_cases.cpp`) times the warp row's voice through the pool on `WarpToneChain` (the warp
source, `ShaperStage`, `FilterAmpStage`) against today's `WarpVoiceChain` (`fp_pool_warp_N`), the PLAIN sound at 1, 2 and
4 parts. The shaper runs at amount 0.6; the LPG at level 0.8, colour 1 and decay 1, so a struck part stays open through
the timing.

**Measured** on 2026-12-06 (5083f7da5: the shaper block-only, the LPG paths at their 8-sample control rate with the
envelope kept in its own runs, each tone case's blocks built as a row builds them on its path; case state in SDRAM),
medians of three runs of one image, n = 128, cycles per voice-sample; the runs agree to within 0.9 cycles.

| Case | 1 part | 2 parts | 4 parts |
|---|---:|---:|---:|
| `fp_pool_warp_N` (today's chain) | 609.88 | 403.61 | 265.05 |
| `fp_tone_plain_N` (None, SvfAmp) | 612.10 | 405.52 | 266.25 |
| `fp_tone_follow_N` (LPG followed) | 720.09 | 474.21 | 311.91 |
| `fp_tone_strike_N` (LPG struck) | 723.31 | 461.82 | 305.70 |
| `fp_tone_fold_N` | 749.22 | 503.92 | 324.76 |
| `fp_tone_fold2_N` | 748.77 | 502.68 | 325.12 |
| `fp_tone_parabolic_N` | 703.39 | 466.63 | 300.13 |
| `fp_tone_table_N` | 730.05 | 482.38 | 324.36 |
| `fp_tone_crush_N` | 734.32 | 490.28 | 305.69 |
| `fp_tone_drive_N` | 674.74 | 454.36 | 292.97 |

Controls: `calibration_loop` 32.03, `delay_feedback_chain_analog` 165.91, `delay_feedback_chain_digital` 12.39.

- **The tone chain costs a little with nothing chosen:** 2.22, 1.91 and 1.20 cycles per voice-sample over today's
  chain at 1, 2 and 4 parts, apart from the runs' spread but within what code placement moves between images (today's
  chain itself read 608 to 615 for one part across this list's images). The shaper is block-only, so on NONE it returns
  at once; what is left is the filter/amp's larger stage state in the fused tail and its per-block dispatch.
  `audio::pool::kToneChainCosts` books it. An earlier build with a steppable shaper compiled the fused tail for every
  kind times every filter/amp variant, and the `float_instrument` image overflowed SRAM by 422 KB.
- **The LPG at its control rate** adds 108 (followed) and 111 (struck) cycles a sample over the SVF and amplifier for
  one part, 46 and 39 a voice at four. Run per sample (the vactrol and the gate's tangent and refined reciprocal
  every sample) it added 207 and 261 for one part, 81 and 76 a voice at four. The control rate is the spike's ramped
  R = 8 (`spike/lpg-control-rate`: 0.7 % RMS from the per-sample kernels on a gated note; standalone, 260 → 100 cycles
  for one voice). A PTM trace of one followed voice (range-filtered to the pool's code) put the rest of its cost in
  the fused loop (89 cycles a sample against the plain voice's 30: the envelope, the ramps and the gate's filter, a
  serial chain) and, per 8-sample chunk, the control point (276 cycles) and the run's entry (88); a first build also
  re-prepared the envelope at every control point (another 248 cycles a chunk), which keeping the envelope in its own
  runs removed (139 → 108 cycles a sample for one followed part).
- **As voice lanes the shapers cost 63 to 137 cycles for one part** (measured before sample lanes), DRIVE and
  PARABOLIC (arithmetic only) the least, the folds (a Hermite read of four points a sample) the most; at four parts the
  folds and TABLE are the dearest per voice (58 to 61). One part and two now run sample lanes (below), which costs
  less.
- `audio::pool::tone_costs` books each row's tone from these: the chain's own, then the kind's at each width's chosen
  layout (`shaper_costs`: `kToneShaperSampleCosts` or `kToneShaperCosts`, as `kShaperSampleLaned` says) and the path's
  (`kToneFilterAmpCosts`), each case less `fp_tone_plain_N` times its parts
  (`src/instruments/modern/audio/pool/tone.cppm`), added by `WarpRow::costs_for` and `WfmRow::costs_for`. A
  `fp_tone_<kind>_N` case runs the chosen layout, so it re-measures that layout's entry only
  (docs/dev/device_benchmarking.md, section 5). WFM books the same tables: the stages are the same, measured on the warp
  voice.
- **The `float_instrument` list's image does not link with the tone stages:** its base has about 8 KB of SRAM left
  (`.init_array` ends at 0x202e9020, the RTT reserve starts at 0x202eb000), so the instrument-level comparison waits on
  room in that image.


### The shaper's layout: sample lanes against voice lanes (2026-12-11)

The claim under test: one voice's consecutive samples in the lanes (sample lanes) almost always beat a voice per lane
(voice lanes), "due to caching". The `sample_lanes` list (docs/dev/device_benchmarking.md, section 5) times the tone
voice on SvfAmp with its shaper forced to either layout, per kind at 1 to 8 parts, warm and cold (each block after a
256 KiB SDRAM sweep, the sweep's own cost subtracted). Cycles per voice-sample at n = 128, the whole voice (warp
source, shaper, SVF and amp), from `tools/sample_lanes_breakover.py table`; the runs are in
`.superpowers/estate/sample-lanes/` (b08874022).

| kind | parts | warm voice | warm sample | cold voice | cold sample |
|---|---|---|---|---|---|
| fold | 1 | 752.38 | 677.09 | 957.24 | 904.19 |
| fold | 2 | 486.27 | 466.04 | 724.81 | 712.54 |
| fold | 4 | 324.61 | 333.79 | 511.50 | 523.27 |
| parabolic | 1 | 706.63 | 653.26 | 839.21 | 797.46 |
| parabolic | 2 | 461.35 | 441.97 | 658.78 | 643.06 |
| parabolic | 4 | 299.07 | 309.82 | 470.18 | 482.58 |
| table | 1 | 733.22 | 683.51 | 995.50 | 953.49 |
| table | 2 | 477.88 | 472.02 | 739.13 | 737.05 |
| table | 4 | 328.64 | 347.49 | 526.24 | 539.73 |
| crush | 1 | 737.94 | 662.83 | 893.61 | 822.26 |
| crush | 2 | 476.55 | 451.27 | 678.01 | 660.47 |
| crush | 4 | 304.27 | 318.82 | 478.79 | 494.92 |
| drive | 1 | 678.72 | 645.34 | 846.56 | 815.49 |
| drive | 2 | 447.64 | 434.18 | 663.54 | 649.78 |
| drive | 4 | 292.22 | 302.07 | 469.73 | 475.62 |

| fold2 | 1 | 759.50 | 680.59 | 980.12 | 903.03 |
| fold2 | 2 | 492.23 | 468.74 | 726.43 | 707.14 |
| fold2 | 4 | 323.79 | 337.08 | 512.25 | 523.90 |

At 3, 5 and 8 parts the bank shapes mix widths and the winner follows them: voice
lanes at 3 and 8 for every kind, a near tie at 5 (a Poly4 bank plus a Mono one).

- **The answer: sample lanes win where voice lanes leave lanes empty, and lose where they fill them.** Mono (one
  part, three of four lanes idle as voice lanes) and Poly2 (`Pack<f32, 2>`, half a NEON register) win as sample lanes
  for every kind, warm and cold; Poly4 loses for every kind, warm and cold, by 1 to 6%. As a shaper's own cost
  (`kToneShaperSampleCosts` against `kToneShaperCosts`, after the fix pass's re-measure below), sample lanes take one
  part's shaper from 59–139 to 26–64 cycles, a Poly2 bank's down 8–35%, and a Poly4 bank's up 15–36% (the transposes
  into and out of the columns).
  `kShaperSampleLaned` is {sample, sample, voice} for every kind; the `choice` command found warm and cold agree.
- **It is not caching.** The PMU counters are the same in both layouts to within the column buffer's own lines:
  L1D refills per voice-sample differ by 0.15 at most, warm and cold (fold at 4 parts: 0.36 against 0.37 warm, 2.09
  against 2.21 cold), and DC stall cycles mostly by under 3% (cold fold at 4: 188.35 against 191.15), the cold Mono
  cases by up to 11% *more* for sample lanes (fold 199.84 against 221.57), which still win. Cold runs add about
  2 L1D refills and 120–280 stall cycles per voice-sample to both layouts alike. The win at Mono and Poly2 is lane
  occupancy: the same instructions over four useful lanes instead of one or two. At Poly4 every lane is already
  useful, and the transposes are pure cost.
- **A Poly bank renders every lane as sample lanes, parked ones too:** the stage cannot tell a parked lane (the pool
  holds it at rest), so a three-part bank (a Poly4 with a lane parked) pays for four columns. Production never meets
  it, as Poly4 runs voice lanes and a Poly2 bank always has two parts, but it raises the `sl_*_3_sample` figures.
- **The kernels alone** (`sl_kernel_*`, n = 128, cycles per channel-sample): ClipDrive 49.20 Mono, 21.84 sample lanes,
  31.47 Poly 4; Folder PARABOLIC 60.25, 26.48, 36.27; Folder FOLD 113.39, 51.36, 61.46. One kernel over sample lanes
  even beats Poly 4 per sample, as the TimeLanes spike found (2.2–2.3×), because it needs no transpose; in the pool
  the shaper sits between other stages in the voice's own buffers, so a Poly bank's sample lanes pay the columns.
- **The booked costs are measured where they run.** `float_pool_stages` re-measured three times at the branch's
  head (fp_tone_<kind>_1 and _2 sample-laned, _4 voice-laned; spread 0.1–2.8 cycles), each shaper less
  `fp_tone_plain_N` times N:

  | kind | Mono (sample) | Poly2 (sample) | Poly4 (voice) |
  |---|---|---|---|
  | fold | 58.57 | 128.78 | 248.74 |
  | fold2 | 59.59 | 130.93 | 252.56 |
  | parabolic | 33.28 | 80.50 | 143.76 |
  | table | 64.18 | 143.67 | 254.12 |
  | crush | 41.30 | 93.24 | 162.24 |
  | drive | 25.63 | 64.59 | 108.78 |

  These are the chosen layouts' entries; the other layout's come from them and the breakover's difference per bank.
  The voice-laned Mono entries derived that way (59.01 to 138.50) sit within 5.8 cycles of the voice-laned figures
  measured before this branch (62.64 to 137.12), so the two benches agree. The Poly4 entries rose 1.9–21.7 cycles over the
  old table (TABLE the most, 232.44 to 254.12), which runs voice lanes as before: drift since that measurement, not
  this change.
- **The stream bench shows no shaper.** Neither of its songs (the card's upgraded Cordae.json and Glitchy_2.json) has
  a float row, so no shaper slot sounds in it; three rounds against the merge base (audio-timing on) found every
  render figure's range overlapping base's (steady `voice_render_kcyc` −3%, `players_kcyc` +2%; no new underruns).
  The cases that show the change are `sl_*` above and `fp_tone_<kind>_1` in `float_pool_stages`.

### Look-ahead on the SvfAmp tail

A Mono bank's fused tail can step its SVF and envelope four samples at a time in closed form (`audio::pool::LookAhead`,
`kChainLooksAhead`; docs/dev/dsp_component_architecture.md). The `look_ahead` list
(`DELUGE_DSP_BENCH_CASES=look_ahead`, docs/dev/device_benchmarking.md section 5) times each SvfAmp voice alone in a
one-part pool forced exact or looking ahead, warm and cold (cold less `la_cold_sweep`). Measured 2026-12-11 at
67c15a9d6: three rounds of the three batches on the rig, n = 128, the mean ± half the spread of the rounds, cycles per
sample, with l1d_refill / dc_stall per sample in brackets:

| voice | warm exact | warm ahead | cold exact | cold ahead | look-ahead |
|---|---|---|---|---|---|
| BLEP (`BlepVoiceChain`) | 84.45 ± 0.07 (0.00 / 0.0) | 97.36 ± 0.01 (0.00 / 0.0) | 89.72 ± 6.41 (0.46 / 4.6) | 94.94 ± 12.64 (0.53 / −2.9) | off |
| warp (`WarpToneChain`) | 614.22 ± 0.29 (0.01 / 0.2) | 624.18 ± 0.99 (0.01 / 0.2) | 769.46 ± 14.67 (2.18 / 144.0) | 774.04 ± 10.69 (2.17 / 138.9) | off |
| WFM (`WfmToneChain`) | 154.01 ± 0.06 (0.00 / 0.0) | 161.66 ± 0.08 (0.00 / 0.0) | 256.59 ± 6.99 (1.70 / 102.1) | 256.96 ± 7.41 (1.72 / 93.8) | off |
| resonator (`ResonatorToneChain`) | 90.24 ± 0.05 (0.00 / 0.0) | 99.62 ± 0.14 (0.00 / 0.0) | 103.55 ± 17.21 (1.03 / 12.7) | 103.97 ± 9.10 (1.14 / 3.8) | off |

Warm, look-ahead costs every voice more: 12.9 cycles per sample on the BLEP voice, 10.0 on warp, 7.7 on WFM and 9.4
on the resonator, each far outside its spread. Cold, the rounds disagree by more than the forms differ (the
single-round decision flips between rounds), and every voice's mean favours exact. So no chain looks ahead:
`kChainLooksAhead` stays false everywhere, the cost tables are unchanged, and look-ahead is there only for a pool that
forces it (`LookAhead::On`).

**Where the cycles go** (a PTM trace of `la_warm_blep_exact` against `la_warm_blep_ahead`, 2026-12-11 at e835a8647,
each image's `render_plain` for the Mono bank and the look-ahead setup traced; per sample at n = 128):

| | exact | look-ahead | difference |
|---|---|---|---|
| the sample loops | 74.0 (one fused loop: oscillator, SVF, amplifier) | 47.0 (the oscillator into the bank's buffer) + 35.75 (143 a group of four: SVF and amplifier) | +8.75 |
| `Svf::look_ahead`, 307 cycles a block | – | 2.40 | +2.40 |
| `Envelope::look_ahead`, 70 cycles a run | – | 0.55 | +0.55 |
| the rest of the bank's render, per block | 1.16 (149) | 1.72 (220) | +0.56 |
| total | 75.2 | 87.4 | +12.2 (the bench: +12.6) |

The setup is a fifth of the cost: caching the SVF's table would save 2.4 at most. Most of it is splitting the fused
loop: the in-order A9 overlaps the SVF and amplifier with the oscillator's latency there (they add about 27 a sample
to its 47), and the groups of four take 35.75 alone. A look-ahead tail would have to run its groups under about 24
cycles a sample to win on this voice.

The splits (`la_split_<voice>_<parts>`, each part alone in a look-ahead Mono bank) cost the same per voice-sample at
every width: BLEP 97.5 at 2, 3 and 4 parts, warp 619.0, 619.2 and 619.7. The Poly banks are far cheaper (the fused
`fp_pool_blep_2`/`_4`, 52.63 and 48.36, above; `fp_tone_plain_2`/`_4`, 405.52 and 266.25), so a wider sample-laned
tail is not worth building on this evidence.

## Bench placement

The bench's case state (`case_set()`, every list's cases in one object, about 55 KB) lives in SDRAM since 2026-11-10:
an image links all of it whichever list it runs, and on-chip SRAM no longer had room once the physical and Macro lists
were added. A case's state is in the caches by the time it is timed, after its warm-up blocks, and the physical and
`float_voice` lists and every control read the same as before. Where a Poly kernel keeps state in memory beside
2 KB streams, its figure depends on where the state sits against the streams (the Macro list's Poly4 cases moved by up
to 36%), through the 1 KB alias of [`SharedBlocks`](../../src/deluge/bench/cases.cpp). Return the set to SRAM when
SRAM frees up, and compare figures across that change only through the controls.

## Open questions

- Whether NEON-sourced stores overlap with arithmetic in kernels that do much more work per sample than a gain. The
  filter kernels do not answer it: they run on the integer core and the VFP, with no NEON in their loops. Measure it
  with the first NEON kernel of that weight.
- The `wavetable` bench case costs about 336 cycles per sample. Look at it when the oscillators move to the kernel form.
- `Mono::render_block` calls `std::span::size()` and `data()` per block, and both are out of line at the shipping flags.
- The DX7 MkI ops take their gains twice per block, in the gate and in `Mono<Operator>`'s `prepare` (108-196 cycles
  per block over the old engine), and the six operators are walked one `Mono` at a time; fusing them into one step is
  a further bench question.
