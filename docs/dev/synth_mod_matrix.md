# The synth's mod matrix runtime

The Deluge instrument's patch cables run as a compiled matrix program, evaluated once a block for the sound and once
for each voice. The arithmetic is the instrument's q31 patching, bit for bit, so it keeps its sound. This page
describes the runtime as built; the design and its reasons are in the mod-matrix specs.

## Where it lives

The module `deluge.instruments.classic.audio.matrix` (`src/instruments/classic/audio/matrix.cppm`), its partitions in
`src/instruments/classic/audio/matrix/`:

| Partition | What it holds |
|---|---|
| `:rules` | What each patched param and cable is, by typed id: its scope (voice or sound), chain (multiply, add, depth), curve, cable sum, neutral, reach and final-word format; the depth shapes and source conversions; `final_word` |
| `:routing` | `compile_routing` (the cables into each scope's destinations, in patching order) and `usability_of` |
| `:program` | `compile_program` (the routing into a program, in one block sized to fit): one `ScopeView` of tables per scope |
| `:arithmetic` | The q31 arithmetic: a cable's term, the chains' steps, a preset's term, and the four-lane forms the uncabled bulk uses |
| `:plane` | `Block` (what a pass reads besides its program: each param's preset, each cable's depth) and `ParamPlane<Scope>` (a scope's sources and final values, and its pass) |

The curves (`ParamCurve`: square, linear, bipolar, exponential, the release table) are `deluge.dsp.fixed.curves`'s
(`src/dsp/fixed/curves/param_curve.cppm`), scalar and four lanes at a time.

`PatchCableSet` compiles the program right after it compiles its routing and owns the block. `Sound::matrixBlock`
gathers a `Block`; the sound's `params` and each voice's plane are `ParamPlane`s.

## The program

Each scope's `ScopeView` points into the program's block:

- **Source reads** (`read_source`, `read_conversion`): each distinct pair of a source and the way a cable reads it
  (as is, unipolar, aftertouch bipolar, aftertouch as a depth). Cables that read a source the same way share a read.
- **Cable tables**, one entry per cable, in the routing's order: `cable_read`, `cable_depth` (the cable's index into
  the block's depths), `cable_range` (the `RangeIndex` of the depth result that scales it, or none), `cable_mode` (its depth shape:
  plain, or one of the squared shapes some add-chain params give their cables; on the master pitch the shape also
  depends on whether the source is velocity).
- **Destinations**: depth destinations first, then param destinations, each with its run of cables, its chain, its
  cable sum, its param's runtime index (or its depth result's index), and the sources its cables read. The pass reads
  a param's curve from its rules.
- `sources_patched` (the sources any cable reads) and `cabled` (one bit per param with cables).

## A pass

`ParamPlane::patch(block, sources_changed)` runs each block:

1. Return at once if no patched source changed.
2. Convert each source read's source once.
3. Every depth destination: its cables' terms multiplied, through the linear curve, into the pass's own depth
   results.
4. Each param destination one of whose sources changed: its cables in order, each term the read's value scaled by
   the cable's depth (shaped on an add chain), then by its depth result; a multiply chain starts from the preset and
   multiplies each term in, an add chain sums the terms, doubles them for a doubled sum (the wavetable positions) and
   adds the preset.
   The curve for the param's kind gives the final value.

`patch_all` (a note's first patching, and the sound's whenever it re-patches every param) first computes every
param as if uncabled, then runs every destination as above, overwriting the cabled params. The square-, linear- and
bipolar-curve runs go four at a time, with any remainder of fewer than four through the scalar curve; the
exponential-curve params go one by one, skipping the cabled. `patch_uncabled` sets one param from its preset alone.

Each pass's depth results are its own, in the pass's workspace, recomputed every pass: a cable a depth destination
scales reads its own voice's (or sound's) current result, and no pass, on either tier, reads another's.

## Exactness of the Argon forms

The four-lane forms equal the scalar ones lane for lane: `tests/unit/dsp/param_curve_spec.cpp` holds the curves to
that over every neutral and a spread of combinations, and `tests/unit/dsp/matrix_exactness_spec.cpp` the uncabled
bulk over every param the four-lane curves compute, on x86, under UBSan and on ARM under qemu.

- The doubling multiply is `vqdmulh` then an arithmetic shift right by 1: floor(floor(2ab / 2^32) / 2) =
  floor(ab / 2^32), which is `smmul`, as long as the doubling does not saturate. NEON saturates only INT32_MIN times
  INT32_MIN. SIMDe's portable `vqdmulh` (what the host and spec builds run) saturates whenever its first operand is
  INT32_MIN, so the first operand is always one that never is: a reach (positive) or a neutral value (zero or
  positive).
- `uncabled_multiply(term)` is `term & ~7`. An uncabled multiply chain is `multiply_step(kOne, term) - kOne` =
  `lshift_and_saturate<3>(smmul(2^29, term + 2^29)) - 2^29`. With the term in [-2^30, 2^30] (a preset times a
  reach of at most 2^30), `smmul(2^29, x)` is `x >> 3`, the 29-bit clamp never bites, and the shifts drop the low
  three bits; 2^29 is a multiple of 8, so subtracting it back leaves the term with those bits cleared.
- The four-lane curves follow the scalar `curve_square`, `curve_linear` and `curve_bipolar` operation for operation;
  the square curve's square is a wrapping 32-bit multiply in both.

## Speed

On the device (the DSP bench's `matrix_q31_*` cases: 14 cables, two of them depth cables, over 8 voices and the
sound), against the Patcher (the frozen reference in `tests/unit/dsp/reference_patcher.cpp`, as an image of its own), in
cycles over 128 blocks:

| Case | Patcher | Matrix |
|---|---|---|
| Held note (`typical`) | 708,385 | 696,416 |
| Every source moving (`all`) | 902,810 | 864,483 |
| Every note starting (`initial`) | 1,823,155 | 1,799,989 |

(Medians of three interleaved runs on one device.)

In the stream bench (a song playing, then loading while it plays), the matrix's sound pass costs the same as the
Patcher's on held notes and 4.6 % less while loading, and voice rendering is about 1 % cheaper, with no underruns
in either. The sound's pass runs once a block with the cache cold, so its gather reads the routed params from the
program the pass reads next rather than from the routing: one structure to bring in, not two.

The cable products stay scalar. A cable-major form that multiplied four cables at a time with NEON was measured
about 11 % slower: at a dozen cables, gathering each group's reads, depths and ranges into lanes and moving values
between the core and NEON registers cost more than the multiplies saved.
