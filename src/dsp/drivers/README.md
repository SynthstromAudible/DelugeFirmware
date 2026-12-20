# dsp/drivers

The loops that run a kernel over a block, the module `deluge.dsp.drivers` (`../drivers.cppm`, its partitions here).
A kernel writes only its per-sample arithmetic; a driver steps it over a block on the path its step type picks (scalar,
SIMD, stereo SIMD), writes every sample including a partial final step, and keeps rendering in place safe. Built on
`deluge.dsp.core` and `deluge.dsp.vector`, which it imports without re-exporting: a file that names their types
imports them itself.

- **`:mono`**: `Mono<K>`, a kernel as a mono component, one Coefficients and one State.
- **`:linked`** and **`:stereo`**: `Linked<K, N>`, one kernel on N interleaved streams sharing one set of
  coefficients, and `Stereo<K>`, its two-channel form, with `as_frames` over an interleaved app buffer.
- **`:control`**: `Control<K>`, a kernel stepped at block rate for control signals.
- **`:chain`**: `Chain<K1, …, Kn>`, a kernel made of kernels, stepped in one pass.
- **`:poly`**, **`:bank`**, **`:copies`**, **`:sample_lanes`**: the float lanes. `Poly<K, N>` and `Bank<K, N, Mix>`
  run N copies of a kernel, one per NEON lane, each with its own settings (`Bank` mixes its lanes down by a `mix::`
  tag); `:copies` is the per-lane code both share. `SampleLanes<K, N>` puts one voice's consecutive samples in the
  lanes instead, computing bit for bit what the kernel's per-sample form does.
- **`:poly_kernel`**: what the lane-wise drivers ask of a kernel, and the loop copies of its State (`looped_state`,
  `copy_stepped`), which the synth's voice pool also uses.

## Rules

- Each driver's per-sample and per-vector code is `[[gnu::always_inline]]`: the app inlines only the cheapest calls, and
  these templates instantiate in its translation units.
- A driver writes every sample of a block, whatever its length, and gives the same result in place as out of place.
- Only what files outside the module name is exported; the rest of each partition's `detail` stays inside it.
