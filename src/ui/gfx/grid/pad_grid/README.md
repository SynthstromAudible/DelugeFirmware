# deluge.ui.gfx.grid.pad_grid

The pads' framebuffer: `PadGrid` (a `Color` per pad, runtime dimensions up to `kMaxGridCols` x `kMaxGridRows`, and
a per-row dirty mask), `GridDimensions` with the Deluge's own `kDelugeGrid`, and `Rect`. The interface is
`src/ui/gfx/grid/pad_grid.cppm`; this directory holds its `:rect` partition. It re-exports `deluge.ui.gfx.color`.

Rules (enforced by `scripts/check_layers.py`, as the `ui-gfx-grid-pad-grid` library in `scripts/layers.toml`):
- May import only `deluge.ui.gfx.color`, `deluge.base.contract` and the C/C++ standard library.
- An index out of range is a precondition (`deluge::contract::expects`), never clipped.
