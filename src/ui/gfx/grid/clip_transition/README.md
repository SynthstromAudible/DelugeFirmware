# deluge.ui.gfx.grid.clip_transition

The frames of a clip's transitions to and from session and arranger: `explode_margined`, the explode over the
destination's image with the rows just off the screen, and `clip_collapse`, an instrument clip's rows collapsing into
(or expanding out of) its session row. Each is a pure function of a `MarginedImage` and its parameters; the caller owns
timing. The interface is `src/ui/gfx/grid/clip_transition.cppm`, its implementation `src/ui/gfx/grid/clip_transition.cpp` beside it.
The waveform's own collapse and explode are pad widgets (`ui/widgets/grid/waveform_collapse.cppm`).

Rules (enforced by `scripts/check_layers.py`, as the `ui-gfx-grid-clip-transition` library in `scripts/layers.toml`):
- May import only `deluge.ui.gfx.grid.pad_grid`, `deluge.ui.gfx.grid.tween` (for `draw_square`), `deluge.ui.gfx.color`,
  `deluge.ui.gfx.palette`, `deluge.base.contract`, `deluge.base.numeric.bits`, and the C/C++ standard library.
- Output grids are Deluge-shaped (`kDelugeGrid`): the margined image is the Deluge's 10 x 18 transition store.
- No division at run time: the explode's scale is a shift, and the keyboard morph's nearness a shift and a divide by a
  constant.
