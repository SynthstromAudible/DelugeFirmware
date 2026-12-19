# deluge.ui.gfx.color

The pads' color, `deluge::ui::gfx::Color`: three 8-bit channels, R G B in that order (the pads' wire format), the
two hue wheels, and the derivations views draw with (`for_tail`, `for_blur`, `grey_out`, `blend`, …). The palette,
`deluge::ui::gfx::colors`, is its own module, `deluge.ui.gfx.palette` (`src/ui/gfx/palette.cppm`), which only the
files that name a palette color import.

The module's interface is `src/ui/gfx/color.cppm`; this directory holds its partition `:color` (the class), and
`src/ui/gfx/color.cpp` defines the hue wheels.

Rules (enforced by `scripts/check_layers.py`, as the `ui-gfx-color` library in `scripts/layers.toml`):
- May import only `deluge.base.bits`, include `base/small_tables.h` and the C/C++ standard library.
- Includes nothing else of gfx: `grid` imports color, never the other way round.
