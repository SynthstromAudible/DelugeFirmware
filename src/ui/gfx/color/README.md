# deluge.ui.gfx.color

The pads' color, `deluge::ui::gfx::Color`: three 8-bit channels, R G B in that order (the pads' wire format), the
two hue wheels, and the derivations views draw with (`for_tail`, `for_blur`, `grey_out`, `blend`, …). The palette is
`deluge::ui::gfx::colors`: the named colors the whole UI shares, and three named sets, `pastel`, `kelly` and `wad`.

The module's interface is `src/ui/gfx/color.cppm`; this directory holds its two partitions, `:color` (the class)
and `:palette`, and `src/ui/gfx/color.cpp` defines the hue wheels.

Rules (enforced by `scripts/check_layers.py`, as the `ui-gfx-color` library in `scripts/layers.toml`):
- May import only `deluge.base.bits`, include `base/small_tables.h` and the C/C++ standard library.
- Includes nothing else of gfx: `grid` imports color, never the other way round.
- The palette constants are `inline constexpr`, so every importer folds their values.
