# deluge.ui.gfx.oled.font

The OLED fonts: `Font` (a face's glyph bitmap and glyph table, as spans, with its render metrics), the face for a
text height, and the glyph metrics that lay out a string (`char_width_px`, `kerning_px`, `string_width_px`, …). The
interface is `src/ui/gfx/oled/font.cppm`; this directory holds its partitions: `:glyph`, exported, and `:faces`, the
five faces' bitmaps and glyph tables, which only `font.cpp` imports. It re-exports `deluge.ui.gfx.oled.metrics`.

Rules (enforced by `scripts/check_layers.py`, as the `ui-gfx-oled-font` library in `scripts/layers.toml`):
- May import only `deluge.ui.gfx.oled.metrics` and the C++ standard library: measuring a string needs no canvas.
- The faces' data is not exported. A caller reaches a face through `font_for_text_height`.
