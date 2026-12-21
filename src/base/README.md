# deluge_base

The vocabulary every library may use: leaf utilities over the standard library. Today: the modules
`deluge.base.contract` (the precondition check), `deluge.base.bits` (bit and shift helpers) and
`deluge.base.fixed_point` (fixed-point formats and their named operations), with `high_word_asm.h` behind them;
integer division through the FPU (`divide.h`), integer limits as constants (`int_limits.h`), the shared lookup
tables (`small_tables.h`), `fixed_vector`, `function_ref`, `constexpr_for`, `panic`, the firmware's error codes
(`error.h`), the sample rate, timer counts and number formatting (`string_format`); and the libraries in its
subdirectories: `alloc/` (the allocator, a crate), `notify/` (the model→UI dirty set and notice queue), `log/` and
`site/` (`deluge.base.log`, `deluge.base.site`: call-site logging), `concurrency/` (the task↔audio publishing
primitives) and `events/` (the event stream's decoder, a crate).

Rules:
- Base is the bottom layer: every library may include it, and it includes no other library of this tree. Its
  `[[library]]` row (`scripts/layers.toml`) allows the standard library, the C headers its C files use, `arm_acle.h`,
  `board_config.h`, the platform's `libdeluge/abi.h` and `libdeluge/trace.h`, and the events crate's
  `deluge_base_events.h`.
- Grouped by concern. A concern with more than one member gets its own directory and library — `numeric/` (bits,
  division, limits, small tables, fixed point), `containers/`, `concurrency/` (the task↔audio publishing primitives
  of `docs/dev/target_architecture.md` §4.2), `text/` — with its own README, `[[library]]` row and namespace
  (`deluge::base::<concern>`). The root keeps only what every layer uses and no concern owns: the contract, `panic`,
  `error`, `function_ref`, the sample rate and timer counts. Root files of those concerns belong in their
  directories.
- New code arrives as C++23 modules (`deluge.base.<concern>.<name>` at `src/base/<concern>/<name>.cppm`); a piece C
  code uses keeps a header with its C ABI.
- Allocation-free and exception-free unless a type's own documentation says otherwise; the audio path uses base.
