# ui/gfx: the deluge.ui.gfx modules

Pure drawing primitives for the Deluge UI stack, as nine modules in two CMake libraries (`deluge_ui_gfx_grid` holds
color, the palette and the grid, `deluge_ui_gfx_oled` the OLED half):

| module | interface | holds |
|---|---|---|
| `deluge.ui.gfx.color` | `color.cppm` | `Color` |
| `deluge.ui.gfx.palette` | `palette.cppm` | `colors`, the palette |
| `deluge.ui.gfx.grid.pad_grid` | `grid/pad_grid.cppm` | `GridDimensions`, `PadGrid` and, as `:rect`, `Rect` |
| `deluge.ui.gfx.grid.tween` | `grid/tween.cppm` | the grid's tweens and, as `:composite`, `composite` |
| `deluge.ui.gfx.oled.metrics` | `oled/metrics.cppm` | the text spacing and size constants, `kFlatGlyph` |
| `deluge.ui.gfx.oled.geometry` | `oled/geometry.cppm` | `Geometry`, `kDelugeOled`, `Point`, `Size`, `Insets`, `Rect` |
| `deluge.ui.gfx.oled.font` | `oled/font.cppm` | `FontId`, `Font`, `font()`, measuring by `FontId` and, as `:glyph`, `Glyph`; `:faces` (not exported) the faces' data |
| `deluge.ui.gfx.oled.canvas` | `oled/canvas.cppm` | `Icon`, `Canvas` (whose text calls name a `FontId`), `OwnedCanvas` |
| `deluge.ui.gfx.oled.icons` | `oled/icons.cppm` | the icon set |

Each re-exports what its interface's types are built from: `palette` and `pad_grid` re-export `color`, `tween` re-exports
`pad_grid`, `font` re-exports `metrics`, `canvas` re-exports `geometry` and `font` (its text calls take a `FontId`),
and `icons` imports `canvas`.

Rules (the imports enforced by `scripts/check_layers.py`, as the `ui-gfx`, `ui-gfx-oled`, `ui-gfx-oled-font`,
`ui-gfx-color`, `ui-gfx-grid-pad-grid` and `ui-gfx-grid-tween` libraries in `scripts/layers.toml`):
- May import only `deluge.ui.gfx.*`, the C++ standard library, `deluge.base.contract` and `deluge.base.numeric.*`.
- No mutable globals. No heap allocation in drawing paths.
- No knowledge of the board: geometry, dimensions and style arrive as values.
- The OLED modules and the grid modules do not import each other.
- `deluge.ui.gfx.oled.font` does not import the canvas: measuring a string needs no framebuffer.
- The sine and exp lookup tables and their linear readers are `deluge.base.numeric.small_tables`'s, shared with DSP.

Run the check locally with `python3 scripts/check_layers.py`; it is also the `layers` ctest.

## `deluge.ui.gfx.color` and `deluge.ui.gfx.palette`

`deluge::ui::gfx::Color` is one pad's three 8-bit channels, with the hue wheels and the derivations views draw with;
`deluge::ui::gfx::colors` is the palette, with three named sets (`pastel`, `kelly`, `wad`). The palette is its own
module, which nothing re-exports, so an edit to it rebuilds only the files that name one of its colors.
`src/ui/gfx/color/README.md` has the rules.

## Preconditions: `deluge::contract::expects`

Memory-safety preconditions here use `deluge::contract::expects` (`src/base/contract.cppm`), which holds whether or
not `NDEBUG` is defined: a `Canvas` built over a span shorter than its geometry, a `PadGrid` indexed out of range, a
tween or `composite` given grids of different dimensions, `zoom` past `kMaxZoomMagnitude`. A failure is a contract
violation: it reports its site and halts, and in a constant expression it is a compile error. Never used for a
condition a caller can legitimately produce at runtime -- clipping, an out-of-range value arriving from the model, a
full queue -- those stay return values.

## `ui::gfx::oled::Canvas`: the clip rect

`Canvas::set_clip(Rect)`/`clear_clip()`/`clip() -> optional<Rect>` (`deluge.ui.gfx.oled.canvas`) bound
*every* drawing routine to a rectangle, pixel for pixel: a glyph, an icon or a rounded invert that
straddles the boundary draws only the part that is inside. The clip is resolved once, into a
private `ClipBox` of four inclusive ints intersected with the canvas, so no drawing loop reads a
`std::optional`, and with no clip set (the default) every routine behaves exactly as it did before
this existed — the clip simply starts out as the whole canvas. The byte-at-a-time blitters
(`draw_graphic_multi_line`, and everything that routes through it: `draw_char`, the string family,
icons) clip vertically with one precomputed bit mask per page rather than a per-pixel test.
`ui::widgets::oled::ClipScope` (`src/ui/widgets/README.md`) is the frame-layer type built on top of this that every
`OledFrame` drawing method opens for its own region.

## `ui::gfx::grid::Rect`: splits and inset

`split_rows(at)`/`split_cols(at)` (`deluge.ui.gfx.grid.pad_grid`'s `Rect`) split into a `(before, after)` pair at a
single row/column position `at` -- the same two-way-at-a-position shape as `ui::gfx::oled::Rect`'s
siblings (`split_rows`/`split_cols`, `deluge.ui.gfx.oled.geometry`, used in `vu` (`ui/widgets/oled/misc.cpp`) as
`rect.split_rows(rect.h / 2)`) and the SDK's `deluge-grid-toolkit::Frame::split_rows`/`split_cols`
(the `imode` module of `deluge-grid-toolkit`). There is no `(n, i)` n-way form (slice `i` of `n` equal
bands): neither sibling has one, and no call site needs it. `inset(int32_t)`
shrinks by one uniform amount on every side (negative grows it) -- the OLED sibling's shape, not
its per-side `Insets`; nothing in the grid toolkit needs asymmetric insets yet.

## `ui::gfx::grid::composite`

`composite(base, overlay, mode, out)` (`deluge.ui.gfx.grid.tween`'s `:composite`) flattens one `PadGrid`
overlay onto another per a `BlendMode`, writing into `out` (which may alias `base`) and marking
only the rows of `out` whose colour actually changed dirty. Ported from
`deluge-grid-toolkit::layer` (its `BlendMode` enum and `apply_layer`), whose `GridLayer` cells are
`Option<Color>` -- `None` meaning transparent. This
`PadGrid` has no such channel, so black (`Color{0, 0, 0}`) stands in for "nothing here" wherever the
SDK's `None` would have:

| mode | rule | vs. the SDK |
|---|---|---|
| `Replace` | overlay pad wins wherever it is **non-black**; a black overlay pad leaves `base` showing through | adapted -- the SDK's `Replace` (`apply_layer`'s `Replace` arm) always overwrites for any non-`None` cell, transparency alone gating it, not colour. Since every `PadGrid` cell is a concrete colour, a non-black overlay pad is what stands in for "this was painted" |
| `Overlay` | `base` pad wins unless it is currently **black**, in which case the overlay pad shows through (regardless of the overlay's own colour) | verbatim (`apply_layer`'s `Overlay` arm) -- the SDK already treats a black *destination* cell as empty, so the substitution above changes nothing here |
| `Tint` | each channel is `base * overlay / 255`, truncating (no rounding) | verbatim (`apply_layer`'s `Tint` arm) |

`tests/unit/ui/gfx/composite_spec.cpp` hand-computes one cell per corner case for each mode (a black
overlay pad, a black base pad, a full-white tint identity, and a truncating tint), pins the
dirty-row marking and in-place aliasing, and freezes a golden `.state` per mode
(`tests/golden/gfx/grid/composite_{replace,overlay,tint}.state`).

## `ui::gfx::grid` tweens

`deluge.ui.gfx.grid.tween` (`ui/gfx/grid/tween.{cppm,cpp}`): pure `from -> to` frame transitions over
`PadGrid`; the caller owns timing and calls one of these once per tick with its own progress parameter. `fade`,
`scroll_horizontal`/`scroll_vertical`, `grey_out`, `smear_scroll_horizontal`/`smear_scroll_vertical`, `zoom`,
`explode` and `expand_collapse` are the set legacy's `origin/main:src/deluge/hid/led/pad_leds.cpp` animates:

| function | ports | notes |
|---|---|---|
| `fade` | `PadLEDs::renderFade` (`origin/main:src/deluge/hid/led/pad_leds.h`) | blend `from`→`to` at `t` (0..65535) |
| `scroll_horizontal`/`scroll_vertical` | `horizontal::renderScroll`/`vertical::renderScroll` | whole-square shift; vertical moves the sidebar with the rows, horizontal does not |
| `grey_out` | `Color::grey_out` applied per pad | sidebar untouched |
| `smear_scroll_horizontal`/`_vertical` | no legacy software routine exists — legacy hands the smooth part to the PIC in hardware, which the host sim and any second display have nothing for | ported from `deluge-grid-toolkit`'s `smear_scroll` animation, with its `blend_static` argument order swapped: the SDK's own code is a whole pixel out of place at a zero offset (verified — an integral `offset_px_16` is byte-identical to `scroll_horizontal`/`_vertical`, the legacy whole-square behaviour, only after the swap) |
| `zoom` | `renderZoom` + `renderZoomWithProgress`/`renderZoomedSquare` | `ZoomParams` incl. `kMaxZoomMagnitude = 5` (`expects`-enforced: the shift arithmetic in `renderZoom`'s port is UB past it) |
| `explode` | `renderExplodeAnimation` | `ExplodeParams` incl. `OccupancyMask from_occupancy` |
| `expand_collapse` | the shared core of `renderInstrumentClipCollapseAnimation` | `ExpandCollapseParams` incl. `row_to_by_row` (per-row destinations, for `renderNoteRowExpandOrCollapse`'s per-note-row targets) and `from_occupancy`/`to_occupancy` |

`OccupancyMask` (a `std::span<const uint32_t>` in `ui::PadMask`'s column-bitset layout) stands in
for legacy's `occupancyMaskStore`/`occupancyMask` where "source pad is non-black" is not the same
question as "was this pad marked occupied" — `View::renderMacros` paints an armed clip's macro pad
black on its flash-off frame and marks it occupied anyway, and that reaches both `explode` and
`expand_collapse`'s callers. An empty span keeps the non-black default (every existing caller and
golden is unaffected); a non-empty one must be exactly `cols()` long (`expects`).

Five legacy quirks are reproduced rather than fixed in `zoom`/`explode`/`expand_collapse` — see
`src/ui/widgets/README.md`'s "Legacy quirks reproduced on purpose" section, which lists them alongside the
ones from the widget layer.

Deferred to later phases (tracked in the UI redesign spec): the raw `uint8_t[]` graphics still on `OLED`.
