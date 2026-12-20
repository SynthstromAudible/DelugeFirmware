# dsp/core

The DSP library's shared layer: what both backends (`fixed/`, the q31 kernels, and `float/`, the f32 kernels) are
written in and run by.

The vocabulary and the kernel framework are the module `deluge.dsp.core` (`../core.cppm`, its partitions here); the
drivers are headers here that import it and `deluge.dsp.vector`.

- **Vocabulary.** The fixed-point formats (`deluge.base.fixed_point`, declared in `deluge::dsp` by `:fixed_point`:
  `Q<F>`, `UQ<F>` and their typed operations, each naming its overflow and rounding), the block spans (`:blocks`:
  `f32`, `Buffer`, `Signal`, `StereoBuffer`, `StereoSignal`), stereo pairs and frames (`:stereo_pair`, `:frame`), lane
  packs (`:pack`, `:lanes`) and the seam to the app's raw `int32_t` buffers (`:buffer_view`).
- **The kernel framework** (`:kernel`, `:mode`, `:concepts`). A kernel is a plain struct of Settings, Coefficients,
  State and a `step`; the concepts in `:concepts` are the contract a component offers its caller, and each component
  asserts its own where it is defined. Only what files outside the module name is exported: the framework's probes
  and fallbacks stay inside it.
- **The drivers**, which run kernels over blocks: `Mono` (one stream), `Linked` and `Stereo` (one kernel on N
  interleaved streams sharing one set of coefficients), `Control` (block-rate control signals), `Chain` (a kernel made
  of kernels, stepped in one pass), and the float lanes' `Poly` and `Bank` (N copies of a kernel, one per NEON lane,
  each with its own settings).
- **Vectors and lanes** are a module of their own, `deluge.dsp.vector` (`src/dsp/vector/`): the NEON forms of the
  fixed-point types, the stereo vectors, the vector steps, and the float packs the lane-wise drivers step.

## Rules

- Depends on the C++ standard library and `base`. The drivers here also import `deluge.dsp.vector` and `argon` (NEON
  on the device, SIMDe on a host); `deluge.dsp.core` reaches neither. Nothing here includes the app (`src/deluge`) or a
  backend.
- Fixed-point arithmetic goes through the typed operations, which map one to one onto Cortex-A9 instructions and have
  portable twins; the specs in `tests/unit/base/fixed_point` check both. A fixed-point parameter documents its Q-format.
- No integer division on the device: divide through the FPU or by shifts (`base/divide.h`).
