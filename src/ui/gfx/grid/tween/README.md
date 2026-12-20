# deluge.ui.gfx.grid.tween

The grid's frame-to-frame transitions -- fade, scroll, smear, grey-out, zoom, explode, expand/collapse -- and
`composite`, one grid drawn over another. Each is a pure function of its input grids and parameters; the caller owns
timing. The interface is `src/ui/gfx/grid/tween.cppm`; this directory holds its `:composite` partition and
`composite.cpp`. It re-exports `deluge.ui.gfx.grid.pad_grid`.

Rules (enforced by `scripts/check_layers.py`, as the `ui-gfx-grid-tween` library in `scripts/layers.toml`):
- May import only `deluge.ui.gfx.grid.pad_grid`, `deluge.ui.gfx.color`, `deluge.base.contract`, `deluge.base.bits`,
  include `base/small_tables.h`, and the C/C++ standard library.
- Every input and output grid shares one `GridDimensions`: a precondition, checked with `deluge::contract::expects`.
