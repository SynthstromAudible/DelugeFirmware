# dsp/core

The DSP library's shared layer: what both backends (`fixed/`, the q31 kernels, and `float/`, the f32 kernels) are
written in and run by.

- **Vocabulary.** The fixed-point formats (`deluge.base.fixed_point`, here through `fixed_point_names.h`: `Q<F>`, `UQ<F>` and their typed operations, each naming
  its overflow and rounding), the samples (`sample.h`), the block spans (`types.h`: `Buffer`, `Signal`), stereo
  frames (`stereo_sample.h`) and the seam to the app's raw `int32_t` buffers (`buffer_view.h`).
- **The kernel framework** (`kernel.h`, `mode.h`, `concepts.h`). A kernel is a plain struct of Settings,
  Coefficients, State and a `step`; the concepts in `concepts.h` are the contract a component offers its caller, and
  each component asserts its own where it is defined.
- **The drivers**, which run kernels over blocks: `Mono` (one stream), `Linked` and `Stereo` (one kernel on N
  interleaved streams sharing one set of coefficients), `Control` (block-rate control signals), `Chain` (a kernel made
  of kernels, stepped in one pass), and the float lanes' `Poly` and `Bank` (N copies of a kernel, one per NEON lane,
  each with its own settings).
- **Vectors and lanes.** The NEON forms of the fixed-point types (`fixed_point_neon.h`), the vector steps, and the
  packs the lane-wise drivers step (`pack.h`, `pack_f32.h`).

## Rules

- Depends on the C++ standard library, `base`, and Argon/SIMDe (only through the vector and lane headers). Nothing
  here includes the app (`src/deluge`) or a backend.
- Fixed-point arithmetic goes through the typed operations, which map one to one onto Cortex-A9 instructions and have
  portable twins; the specs in `tests/unit/dsp/core` check both. A fixed-point parameter documents its Q-format.
- No integer division on the device: divide through the FPU or by shifts (`base/divide.h`).
