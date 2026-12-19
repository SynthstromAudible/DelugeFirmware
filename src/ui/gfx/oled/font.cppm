/// @file
/// @brief The OLED fonts: `FontId`, `Font`, and the glyph metrics that lay out a string.

export module deluge.ui.gfx.oled.font;
import std.compat;

export import :glyph;
export import deluge.ui.gfx.oled.metrics;

export namespace deluge::ui::gfx::oled {

/// @brief An OLED text font: a face, and the line it is set in.
///
/// `Apple7` and `Apple7Padded` are the same Apple ][ glyphs: in a 7-row line, and one row lower in a 9-row line.
enum class FontId : uint8_t { Px5, Apple7, Apple7Padded, MetricBold9, MetricBold13, MetricBold20 };

/// @brief One font: its face's glyph bitmap and glyph table, and the metrics that lay a line of it out.
struct Font {
	FontId id;
	std::span<const uint8_t> bitmap;
	std::span<const Glyph> glyphs;
	uint8_t line_height;     ///< The line's height in pixels: glyph rows plus any gap.
	uint8_t rows;            ///< Rows a glyph occupies, from the line's top plus `y_adjust`.
	int8_t y_adjust;         ///< Rows the glyphs sit below the line's top.
	uint8_t nominal_advance; ///< A character's nominal advance: the pitch of a monospaced row, and of a title.
	bool monospaced;         ///< Every glyph advances `nominal_advance`, whatever its own width.
};

/// @brief The font @p id names.
/// @param id The font.
/// @return Its metrics and face.
const Font& font(FontId id);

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
/// @param f The font to measure in.
/// @return Width in pixels; 0 when the character has no glyph.
int32_t char_width_px(uint8_t the_char, FontId f);

/// @brief Gap in pixels placed after a character when it is followed by another character.
/// @param the_char Character being spaced.
/// @param f The font in use.
/// @param is_last_char True when no character follows, so no gap is added.
/// @return Gap width in pixels.
int32_t char_spacing_px(uint8_t the_char, FontId f, bool is_last_char);

/// @brief Kerning: pixels added to the pen position between two adjacent characters.
///
/// Letters kern case-insensitively. Nothing kerns against a space, and MetricBold9 sets a hyphen 1px further
/// from its neighbours.
/// @param previous_char The character already drawn.
/// @param current_char The character about to be drawn.
/// @param f The font in use.
/// @return The adjustment in pixels: negative pulls @p current_char closer.
int32_t kerning_px(uint8_t previous_char, uint8_t current_char, FontId f);

/// @brief Width in pixels of a whole string, as `Canvas::draw_string` lays it out: the pen's advance
///        (kerning included, no spacing after the last character) or the right edge of the last
///        glyph's ink, whichever is further.
/// @param str String to measure.
/// @param f The font to measure in.
/// @return Width in pixels.
int32_t string_width_px(std::string_view str, FontId f);

/// @brief Width in pixels a side scroller scrolls a string over: each character's width plus its
///        spacing, the last character's included, with no kerning. Main's side scroller measures
///        so, which makes a scrolled label travel a few pixels past its drawn width.
/// @param str String to measure.
/// @param f The font to measure in.
/// @return Width in pixels.
int32_t scroll_width_px(std::string_view str, FontId f);

/// @brief The largest font whose line is no taller than @p line_height, stepping down MetricBold20, MetricBold13,
///        MetricBold9 and Apple7 to Px5, the floor. The shrink-to-fit text paths pick their face with it.
/// @param line_height The tallest line allowed, in pixels.
/// @return That font, or `FontId::Px5` when none fits.
FontId largest_font_within(int32_t line_height);
/// @}

} // namespace deluge::ui::gfx::oled
