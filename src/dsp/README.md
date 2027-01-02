# Shared DSP code

The files under `core/` and `fixed/` are copied verbatim from the `next` branch (next@c6088722f), so the same
oscillator code builds on both branches. **Edit them on `next` and copy them back here**, rather than changing them
on main.

The exceptions, which are main's own:

- `CMakeLists.txt` (this directory): builds `fixed/` as `deluge_dsp_fixed`, the way main builds its `deluge_dsp`.
- `fixed/osc/analog/`: written for both branches at once. Changes made here are copied to `next`.
- `float/filter/bandpass_trio.h`: written for both branches at once, and identical on both. It includes nothing of
  either: its lanes and their math come through a policy. next's policy is `bandpass_trio_pack.h` (dsp::Pack and the
  float library); main's is `float/filter/bandpass_trio_neon.h`, main's own, since next's Pack does not build under
  GCC.

## Phases and wrapping

A phase in `fixed/osc/analog/` is a 32 bit integer which wraps round at the end of each cycle, and some of its sums
wrap on purpose too (a sample added past full scale, as NEON adds it, or `lean_at()`'s -1). In a signed lane that
wrap is undefined behaviour, in the firmware as on a computer, even though NEON's add wraps.

- Add and subtract a phase, or anything else meant to wrap, with `wrapping_add()` and `wrapping_subtract()`
  (`core.h`). They work on the lanes as unsigned, which wraps by definition, with the same bits and the same NEON
  instructions.
- The specs (`tests/spec`) find a wrap left signed when built with `-DTESTS_UBSAN=ON`: CI doesn't run them so.
