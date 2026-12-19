/// @file
/// @brief The OLED fonts: `Font`, the face for a text height, and the glyph metrics that lay out a string.

export module deluge.ui.gfx.oled.font;
import std.compat;

export import :glyph;
export import deluge.ui.gfx.oled.metrics;

export namespace deluge::ui::gfx::oled {

/// @brief Which glyph bitmap/table pair a Font uses.
enum class FontId : uint8_t { Px5, Apple7, MetricBold9, MetricBold13, MetricBold20 };

/// @brief One selectable OLED text style: a glyph bitmap/table pair plus the render metrics
/// drawChar and the metric helpers below need to lay it out.
struct Font {
	FontId id;
	std::span<const uint8_t> bitmap;
	std::span<const Glyph> glyphs;
	uint8_t native_height; ///< Rows in the bitmap.
	/// Rows actually drawn.
	///
	/// @note Sentinel 0: render at whatever height the caller asked for, unchanged. An unlisted
	///       requested height (e.g. 15, on a taller-than-48px panel) then draws the 20px font
	///       clipped/stretched to the caller's own height instead of being forced to 20.
	uint8_t render_height;
	int8_t y_adjust; ///< Added to pixelY before drawing (render_height 9 -> +1, for the 9-row Apple face).
	bool monospaced; ///< Apple ][: every glyph advances kTextSpacingX regardless of its own width.
};

/// @brief Look up the Font that renders at a given text height.
/// @param text_height Requested pixel height (5/6/7/8/9/10/13/20). Any other height falls back
///        to the 20px face.
/// @return The matching Font.
const Font& font_for_text_height(int32_t text_height);

/// @brief Glyph table index for a character.
///
/// Lowercase folds to uppercase because lowercase glyphs were snipped from the tables.
/// @param c Character to look up.
/// @return Index into a font's glyph table; <= 0 means "not drawable".
int32_t glyph_index(uint8_t c);

/// @{
/// @name Glyph metrics
///
/// Pure functions over the font tables -- no framebuffer needed. `Canvas` forwards to these
/// for callers that already have one; a caller that only wants to measure a string (e.g. the
/// UI toolkit's `measure()`) does not need to conjure a canvas just to do it.

/// @brief Width in pixels of one character.
/// @param the_char Character to measure.
/// @param text_height Font height to measure at.
/// @return Width in pixels; 0 when the character has no glyph.
int32_t char_width_px(uint8_t the_char, int32_t text_height);

/// @brief Gap in pixels placed after a character when it is followed by another character.
/// @param the_char Character being spaced.
/// @param text_height Font height in use.
/// @param is_last_char True when no character follows, so no gap is added.
/// @return Gap width in pixels.
int32_t char_spacing_px(uint8_t the_char, int32_t text_height, bool is_last_char);

/// @brief Kerning: pixels added to the pen position between two adjacent characters.
///
/// Letters kern case-insensitively. Nothing kerns against a space, and the 10px font sets a hyphen
/// 1px further from its neighbours.
/// @param previous_char The character already drawn.
/// @param current_char The character about to be drawn.
/// @param text_height Font height in use.
/// @return The adjustment in pixels: negative pulls @p current_char closer.
int32_t kerning_px(uint8_t previous_char, uint8_t current_char, int32_t text_height);

/// @brief Width in pixels of a whole string, as `Canvas::draw_string` lays it out: the pen's advance
///        (kerning included, no spacing after the last character) or the right edge of the last
///        glyph's ink, whichever is further.
/// @param str String to measure.
/// @param text_height Font height to measure at.
/// @return Width in pixels.
int32_t string_width_px(std::string_view str, int32_t text_height);

/// @brief Width in pixels a side scroller scrolls a string over: each character's width plus its
///        spacing, the last character's included, with no kerning. Main's side scroller measures
///        so, which makes a scrolled label travel a few pixels past its drawn width.
/// @param str String to measure.
/// @param text_height Font height to measure at.
/// @return Width in pixels.
int32_t scroll_width_px(std::string_view str, int32_t text_height);
/// @}

} // namespace deluge::ui::gfx::oled
