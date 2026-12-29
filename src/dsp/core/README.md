# dsp/core

The DSP library's shared layer: what both backends (`fixed/`, the q31 kernels, and `fp/`, the f32 kernels) are
written in and run by.

The vocabulary and the kernel framework are the module `deluge.dsp.core` (`../core.cppm`, its partitions here).

- **Vocabulary.** The fixed-point formats (`deluge.base.numeric.fixed_point`, declared in `deluge::dsp` by
  `:fixed_point`: `Q<F>`, `UQ<F>` and their typed operations, each naming its overflow and rounding), the block spans
  (`:blocks`: `f32`, `Buffer`, `Signal`, `StereoBuffer`, `StereoSignal`), stereo pairs and frames (`:stereo_pair`,
  `:frame`), a selection from a stereo pair (`:channel_select`), lane packs (`:pack`, `:lanes`), the seam to the app's raw `int32_t` buffers (`:buffer_view`), and the
  supersaw's tuning both backends' supersaws play (`:supersaw_tuning`).
- **The kernel framework** (`:kernel`, `:mode`, `:concepts`). A kernel is a plain struct of Settings, Coefficients,
  State and a `step`; the concepts in `:concepts` are the contract a component offers its caller, and each component
  asserts its own where it is defined. Only what files outside the module name is exported: the framework's probes
  and fallbacks stay inside it.
- **Vectors and lanes** are a module of their own, `deluge.dsp.vector` (`src/dsp/vector/`): the NEON forms of the
  fixed-point types, the stereo vectors, the vector steps, and the float packs the lane-wise drivers step.
- **The drivers**, which run kernels over blocks, are another, `deluge.dsp.drivers` (`src/dsp/drivers/`).

## Rules

- Depends on the C++ standard library and `base` only: no Argon (`deluge.dsp.vector` and `deluge.dsp.drivers` build on
  this with it), and nothing from the app (`src/deluge`) or a backend.
- Fixed-point arithmetic goes through the typed operations, which map one to one onto Cortex-A9 instructions and have
  portable twins; the specs in `tests/unit/base/fixed_point` check both. A fixed-point parameter documents its Q-format.
- No integer division on the device: divide through the FPU or by shifts (`deluge.base.numeric.divide`).
