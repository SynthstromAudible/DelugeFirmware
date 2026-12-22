# deluge_base_numeric

Numbers as the firmware computes them: `deluge.base.numeric.bits` (bit and shift helpers), `.divide` (exact integer
quotients through the FPU and a reciprocal table — the A9 has no integer divide), `.int_limits` (limits as constants),
`.small_tables` (the 257-entry sine and exponent tables and their readers), `.high_word` (the A9's high-word multiplies
as inline asm, ARM only) and `.fixed_point` (`Fixed<S, F>` and its named operations).

Rules:
- Imports only the standard library (`scripts/layers.toml`, row `base-numeric`); `<arm_acle.h>` is its one system
  header. Every library may import it.
- Namespace `deluge::base::numeric`, spelled out at each use.
- Every operation is `constexpr` or `always_inline`, and compiles to the instruction its comment names
  (tests/unit/base/numeric/fixed_point checks the fixed-point ones on the A9).
- No division instruction and no `__aeabi_*div` call in code the audio path runs: divide through `.divide`.
