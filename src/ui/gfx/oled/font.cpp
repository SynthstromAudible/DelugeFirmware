module deluge.ui.gfx.oled.font;
import std.compat;

import :faces;

namespace deluge::ui::gfx::oled {

namespace {
constexpr Font kPx5{.id = FontId::Px5,
                    .bitmap = faces::kPx5Bitmap,
                    .glyphs = faces::kPx5Glyphs,
                    .line_height = 5,
                    .rows = 5,
                    .y_adjust = 0,
                    .nominal_advance = 4,
                    .monospaced = false};
constexpr Font kApple7{.id = FontId::Apple7,
                       .bitmap = faces::kAppleBitmap,
                       .glyphs = faces::kAppleGlyphs,
                       .line_height = 7,
                       .rows = 7,
                       .y_adjust = 0,
                       .nominal_advance = 6,
                       .monospaced = true};
constexpr Font kApple7Padded{.id = FontId::Apple7Padded,
                             .bitmap = faces::kAppleBitmap,
                             .glyphs = faces::kAppleGlyphs,
                             .line_height = 9,
                             .rows = 7,
                             .y_adjust = 1,
                             .nominal_advance = 6,
                             .monospaced = true};
constexpr Font kMetricBold9{.id = FontId::MetricBold9,
                            .bitmap = faces::kMetricBold9Bitmap,
                            .glyphs = faces::kMetricBold9Glyphs,
                            .line_height = 10,
                            .rows = 9,
                            .y_adjust = 0,
                            .nominal_advance = 9,
                            .monospaced = false};
constexpr Font kMetricBold13{.id = FontId::MetricBold13,
                             .bitmap = faces::kMetricBold13Bitmap,
                             .glyphs = faces::kMetricBold13Glyphs,
                             .line_height = 13,
                             .rows = 13,
                             .y_adjust = 0,
                             .nominal_advance = 11,
                             .monospaced = false};
constexpr Font kMetricBold20{.id = FontId::MetricBold20,
                             .bitmap = faces::kMetricBold20Bitmap,
                             .glyphs = faces::kMetricBold20Glyphs,
                             .line_height = 20,
                             .rows = 20,
                             .y_adjust = 0,
                             .nominal_advance = 18,
                             .monospaced = false};
} // namespace

const Font& font(FontId id) {
	switch (id) {
	case FontId::Px5:
		return kPx5;
	case FontId::Apple7:
		return kApple7;
	case FontId::Apple7Padded:
		return kApple7Padded;
	case FontId::MetricBold9:
		return kMetricBold9;
	case FontId::MetricBold13:
		return kMetricBold13;
	case FontId::MetricBold20:
		break;
	}
	return kMetricBold20;
}

int32_t glyph_index(uint8_t c) {
	// 129 represents flat glyph
	if (c == 129) {
		c = '~' + 1;
	}
	else if (c > '~') {
		return 0;
	}

	if (c >= 'a') {
		if (c <= 'z') {
			c -= 32;
		}
		else {
			c -= 26; // Lowercase chars have been snipped out of the tables.
		}
	}

	int32_t charIndex = c - 0x20;
	return charIndex;
}

int32_t char_width_px(uint8_t the_char, FontId f) {
	const int32_t char_index = glyph_index(the_char);
	if (char_index <= 0) {
		return 0;
	}
	const Font& face = font(f);
	if (face.monospaced) {
		return face.nominal_advance;
	}
	return face.glyphs[char_index].width;
}

int32_t char_spacing_px(uint8_t the_char, FontId f, bool is_last_char) {
	// No space after the last character.
	if (is_last_char) {
		return 0;
	}
	const Font& face = font(f);
	if (the_char == ' ') {
		// A monospaced space is a whole advance; Px5's is 2px; a bold font's is 5px more after the 2px its previous
		// character left.
		if (face.monospaced) {
			return face.nominal_advance;
		}
		return f == FontId::Px5 ? 2 : 5;
	}
	// A monospaced font's advance already holds its spacing; Px5 sets 1px between characters, the bold fonts 2px.
	if (face.monospaced) {
		return 0;
	}
	return f == FontId::Px5 ? 1 : 2;
}

namespace {

struct KerningRule {
	FontId font;
	uint8_t previous_char;
	uint8_t current_char;
	int8_t adjustment;
};

/// Letters kern case-insensitively: the rules are written in uppercase.
constexpr uint8_t normalise_kerning_char(uint8_t the_char) {
	if (the_char >= 'a' && the_char <= 'z') {
		return static_cast<uint8_t>(the_char - ('a' - 'A'));
	}
	return the_char;
}

/// Kerning rules for character pairs in each font.
constexpr auto kKerningRules = std::to_array<KerningRule>({
    // Title/menu font.
    {.font = FontId::MetricBold9, .previous_char = 'A', .current_char = 'Y', .adjustment = -2},
    {.font = FontId::MetricBold9, .previous_char = 'Y', .current_char = 'A', .adjustment = -2},
    {.font = FontId::MetricBold9, .previous_char = 'A', .current_char = 'V', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'A', .current_char = 'W', .adjustment = -2},
    {.font = FontId::MetricBold9, .previous_char = 'A', .current_char = 'T', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'T', .current_char = 'A', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'F', .current_char = 'A', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'P', .current_char = 'A', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'V', .current_char = 'A', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'W', .current_char = 'A', .adjustment = -2},
    {.font = FontId::MetricBold9, .previous_char = 'W', .current_char = 'J', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = '7', .current_char = 'J', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'W', .current_char = 'O', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'Y', .current_char = 'O', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'Y', .current_char = 'S', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'L', .current_char = 'T', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = '"', .current_char = 'T', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = '4', .current_char = 'T', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = '6', .current_char = 'T', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'L', .current_char = 'V', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'L', .current_char = 'Y', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'O', .current_char = 'Y', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'W', .current_char = '.', .adjustment = -2},
    {.font = FontId::MetricBold9, .previous_char = 'F', .current_char = '.', .adjustment = -2},
    {.font = FontId::MetricBold9, .previous_char = 'T', .current_char = '.', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'V', .current_char = '.', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = '7', .current_char = '.', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'T', .current_char = ',', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'V', .current_char = ',', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = '7', .current_char = ',', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'L', .current_char = '"', .adjustment = -2},
    {.font = FontId::MetricBold9, .previous_char = 'L', .current_char = '\'', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = 'V', .current_char = '/', .adjustment = -1},
    {.font = FontId::MetricBold9, .previous_char = '7', .current_char = '4', .adjustment = -1},

    // 13px font.
    {.font = FontId::MetricBold13, .previous_char = 'W', .current_char = 'A', .adjustment = -4},
    {.font = FontId::MetricBold13, .previous_char = '-', .current_char = 'N', .adjustment = 2},
    {.font = FontId::MetricBold13, .previous_char = 'L', .current_char = 'T', .adjustment = -1},
    {.font = FontId::MetricBold13, .previous_char = '4', .current_char = 'T', .adjustment = -1},
    {.font = FontId::MetricBold13, .previous_char = '6', .current_char = 'T', .adjustment = -1},
    {.font = FontId::MetricBold13, .previous_char = '1', .current_char = '4', .adjustment = -1},
    {.font = FontId::MetricBold13, .previous_char = '6', .current_char = '4', .adjustment = -1},
    {.font = FontId::MetricBold13, .previous_char = '7', .current_char = '4', .adjustment = -2},
    {.font = FontId::MetricBold13, .previous_char = '7', .current_char = '6', .adjustment = -1},
    {.font = FontId::MetricBold13, .previous_char = '7', .current_char = '8', .adjustment = -1},
    {.font = FontId::MetricBold13, .previous_char = '2', .current_char = '9', .adjustment = -1},
    {.font = FontId::MetricBold13, .previous_char = '7', .current_char = '9', .adjustment = -1},

    // 20px font.
    {.font = FontId::MetricBold20, .previous_char = '2', .current_char = '1', .adjustment = -1},
    {.font = FontId::MetricBold20, .previous_char = '2', .current_char = '7', .adjustment = -1},
});

} // namespace

int32_t kerning_px(uint8_t previous_char, uint8_t current_char, FontId f) {
	if (previous_char == ' ' || current_char == ' ') {
		return 0;
	}

	// MetricBold9 sets a hyphen 1px further from its neighbours.
	if (f == FontId::MetricBold9 && (previous_char == '-' || current_char == '-')) {
		return 1;
	}

	previous_char = normalise_kerning_char(previous_char);
	current_char = normalise_kerning_char(current_char);
	for (const KerningRule& rule : kKerningRules) {
		if (rule.font == f && rule.previous_char == previous_char && rule.current_char == current_char) {
			return rule.adjustment;
		}
	}
	return 0;
}

int32_t string_width_px(std::string_view str, FontId f) {
	int32_t advance_x = 0;
	int32_t max_glyph_end_x = 0;

	auto chars_remaining = str.size();
	bool has_previous_char = false;
	uint8_t previous_char = 0;
	for (char const c : str) {
		const auto current_char = static_cast<uint8_t>(c);
		--chars_remaining;
		const int32_t char_width = char_width_px(current_char, f);
		// The last character's spacing is not advanced over, but its draw box is the one draw_string
		// centres the glyph in, which keeps its spacing.
		const int32_t advance_spacing = char_spacing_px(current_char, f, chars_remaining == 0);
		const int32_t draw_spacing = char_spacing_px(current_char, f, false);
		const int32_t draw_width = char_width + draw_spacing;
		const int32_t advance_width = char_width + advance_spacing;

		if (has_previous_char) {
			advance_x += kerning_px(previous_char, current_char, f);
		}

		if (char_width > 0) {
			const int32_t glyph_start_x = advance_x + ((draw_width - char_width) >> 1);
			max_glyph_end_x = std::max(max_glyph_end_x, glyph_start_x + char_width);
		}

		advance_x += advance_width;
		previous_char = current_char;
		has_previous_char = true;
	}
	return std::max(advance_x, max_glyph_end_x);
}

int32_t scroll_width_px(std::string_view str, FontId f) {
	int32_t width = 0;
	for (char const c : str) {
		const auto ch = static_cast<uint8_t>(c);
		width += char_width_px(ch, f) + char_spacing_px(ch, f, false);
	}
	return width;
}

FontId largest_font_within(int32_t line_height) {
	for (const FontId f : {FontId::MetricBold20, FontId::MetricBold13, FontId::MetricBold9, FontId::Apple7}) {
		if (line_height >= font(f).line_height) {
			return f;
		}
	}
	return FontId::Px5;
}

} // namespace deluge::ui::gfx::oled
