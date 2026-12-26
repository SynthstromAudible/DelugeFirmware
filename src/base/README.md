# deluge_base

The vocabulary every library may use: leaf utilities over the standard library. The root holds the module
`deluge.base.contract` (the precondition check) and the headers `panic.h`, `error.h` (the firmware's error codes),
`function_ref.h`, `constexpr_for.h` and `sample_rate.h`. The rest are libraries in its subdirectories: `numeric/`
(bits, FPU division, limits, the shared tables, the A9's high-word multiplies, fixed point), `containers/`
(`FixedVector`, `SegmentedVector`), `concurrency/` (the task↔audio publishing primitives), `text/` (numbers as
text), `alloc/` (the allocator, a crate), `notify/` (the model→UI dirty set and notice queue), `log/` and `site/`
(`deluge.base.log`, `deluge.base.site`: call-site logging). The event stream's format, decoder and device writer are
deluge-sdk's (`deluge-events`, `deluge-events-decode`, `deluge-events-emit`), at the SDK pin.

Rules:
- Base is the bottom layer: every library may include it, and it includes no other library of this tree. Its
  `[[library]]` row (`scripts/layers.toml`) allows the standard library, the C headers its C-facing headers use,
  `board_config.h`, the platform's `libdeluge/abi.h` and `libdeluge/trace.h`, and the event renderer's
  `libdeluge/events.h`.
- Grouped by concern. A concern with more than one member gets its own directory and library — `numeric/` (bits,
  division, limits, small tables, fixed point), `containers/`, `concurrency/` (the task↔audio publishing primitives
  of `docs/dev/target_architecture.md` §4.2), `text/` — with its own README, `[[library]]` row and namespace
  (`deluge::base::<concern>`). The root keeps only what every layer uses and no concern owns: the contract, `panic`,
  `error`, `function_ref`, `constexpr_for` and the sample rate.
- New code arrives as C++23 modules (`deluge.base.<concern>.<name>` at `src/base/<concern>/<name>.cppm`); a piece C
  code uses keeps a header with its C ABI.
- Allocation-free and exception-free unless a type's own documentation says otherwise; the audio path uses base.
