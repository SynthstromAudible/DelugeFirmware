# dsp/vector

The DSP library's vector machinery, the module `deluge.dsp.vector` (`../vector.cppm`, its partitions here). It
re-exports `deluge.dsp.core` and is written on Argon, which it imports as the module `argon` (NEON on the device, SIMDe
on a host).

- **`:fixed_point`**: `FixedVec` and its aliases (`QVec<F>`, `Q16Vec<F>`, …), N lanes of one fixed-point format in one
  NEON register, with the typed operations of `deluge.base.numeric.fixed_point` lane by lane.
- **`:stereo`**: the stereo vectors (`StereoVector`, a `StereoPair` of `QVec<31>`) and their operations.
- **`:step`**: the vector steps the kernel framework runs (`step_traits` for the vector types, loads and stores of a
  step, the partial step at a block's tail).
- **`:pack_f32`**: `Pack<f32, N>`, the float lanes the lane-wise drivers step, with clang's strict float pragma on
  every operation so a lane rounds as its scalar twin does.
- **`:recip_estimate`**: the scalar forms of NEON's reciprocal and reciprocal-square-root estimates, which the float
  packs' host fallbacks and the parity specs use.

## Rules

- Argon only, through its `neon::` wrappers where an operation has no Argon method: a module cannot name the raw
  intrinsics (`<arm_neon.h>` and SIMDe declare them `static`). `:fixed_point`, which spells the NEON vector types, is
  the file `scripts/check_raw_neon.py` exempts.
- Only what files outside the module name is exported; the rest of each partition's `detail` stays inside it.
