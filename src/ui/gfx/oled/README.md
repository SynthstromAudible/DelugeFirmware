# ui/gfx/oled (in deluge_ui_gfx_oled)

The OLED half of the drawing primitives, as modules: `deluge.ui.gfx.oled.metrics`, `.geometry`, `.font` (with its
`:glyph` and `:faces` partitions), `.canvas` and `.icons`. `src/ui/gfx/README.md` lists what each holds.

Rules:
- Import only `deluge.ui.gfx.oled.*`, `deluge.base.contract` and the standard library (`scripts/layers.toml`'s
  `ui-gfx-oled` and `ui-gfx-oled-font` rows).
- Never import the grid modules; `deluge.ui.gfx.oled.font` does not import the canvas.
- No mutable globals, no heap allocation in drawing paths, no knowledge of the board: geometry arrives as values.
