#include "ui/widgets/core/text_wrap.h"

import std.compat;

import deluge.ui.gfx.oled.font;

namespace deluge::ui::widgets::core {

namespace {

using gfx::oled::char_spacing_px;
using gfx::oled::char_width_px;

// "One past the end" of `text` reads as `'\0'` here, since `string_view` has no terminator of its
// own -- so the `== 0` checks below work the way an ordinary C-string end-of-string test would.
// An embedded NUL inside the view ends the wrap early, the same way it would for a
// NUL-terminated string.
char at(std::string_view text, size_t i) {
	return i < text.size() ? text[i] : '\0';
}

// Ports legacy `addCharacterToLine`. Returns false when the character just added pushed the line
// past `max_width_px` -- note that the character is still counted into `line_width` /
// `line_length` either way, and the caller unwinds.
bool add_character_to_line(char c, int32_t max_width_px, gfx::oled::FontId font, int32_t& line_width,
                           int32_t& line_length, int32_t& char_spacing) {
	line_width += char_width_px(static_cast<uint8_t>(c), font);
	// Kept even though the popup font is monospaced.
	char_spacing = char_spacing_px(static_cast<uint8_t>(c), font, false);
	line_width += char_spacing;
	line_length++;
	return line_width <= max_width_px;
}

// Ports legacy `findLineSplitPoint`, returning an index instead of a pointer. It also reports, in `word_width` and
// `word_length`, the line through the word's last glyph that fits (without the gap after it): the whole word when only
// the separator after it overruns, or the part that fits when the word itself does.
size_t find_line_split_point(std::string_view text, size_t word_start, int32_t max_width_px, gfx::oled::FontId font,
                             int32_t& line_width, int32_t& line_length, int32_t& char_spacing, int32_t& word_width,
                             int32_t& word_length) {
	size_t space = word_start;
	while (true) {
		const char c = at(text, space);
		if (c == '\n' || c == ' ' || c == '\0' || c == '_') {
			break; // end of a word
		}
		const int32_t width_before = line_width - char_spacing;
		if (!add_character_to_line(c, max_width_px, font, line_width, line_length, char_spacing)) {
			word_width = width_before;
			word_length = line_length - 1;
			return space; // this character took us over the line width
		}
		space++;
	}

	word_width = line_width - char_spacing;
	word_length = line_length;
	// The separator that ended the word joins the line it ended.
	const char c = at(text, space);
	if (c == '_' || c == ' ') {
		add_character_to_line(c, max_width_px, font, line_width, line_length, char_spacing);
	}
	return space;
}

// Ports legacy `addLine`. The cap is checked by the caller after this call returns, which is why
// `count` can reach `kWrapMaxLines` but never exceed it.
void add_line(WrappedLines& out, std::string_view text, size_t line_start, int32_t line_width, int32_t line_length) {
	const size_t start = line_start < text.size() ? line_start : text.size();
	const size_t len =
	    static_cast<size_t>(line_length) < text.size() - start ? static_cast<size_t>(line_length) : text.size() - start;
	out.lines[out.count] = text.substr(start, len);
	out.widths[out.count] = line_width;
	if (line_width > out.longest) {
		out.longest = line_width;
	}
	out.count++;
}

} // namespace

WrappedLines wrap_lines(std::string_view text, int32_t max_width_px, [[maybe_unused]] int32_t max_chars_per_line,
                        gfx::oled::FontId font) {
	// max_chars_per_line is deliberately unused; see the note in text_wrap.h.

	WrappedLines out{};

	size_t line_start = 0;
	size_t word_start = 0;

	int32_t line_width = 0;  // width in pixels of the line so far
	int32_t line_length = 0; // characters in the line so far
	int32_t line_width_before_this_word = 0;
	int32_t line_length_before_this_word = 0;
	int32_t char_spacing = 0; // pixels added after the last character
	int32_t word_width = 0;   // the line through the last word that fit, without the gap after it
	int32_t word_length = 0;

	// Ports legacy `breakStringIntoLines`; its `goto findNextStringSplitPoint` is this loop, and
	// its two `return`s are the two `break`s below.
	while (true) {
		line_width_before_this_word = line_width;
		line_length_before_this_word = line_length;

		const size_t space = find_line_split_point(text, word_start, max_width_px, font, line_width, line_length,
		                                           char_spacing, word_width, word_length);

		if (line_width <= max_width_px) {
			const char c = at(text, space);
			if (c == '\n' || c == '\0') {
				line_width -= char_spacing; // no gap after the final glyph
				add_line(out, text, line_start, line_width, line_length);
				if (c == '\0' || out.count == kWrapMaxLines) {
					break;
				}
				line_start = space + 1;
				line_width = 0;
				line_length = 0;
				char_spacing = 0;
			}
			word_start = space + 1;
		}
		else if (at(text, space) == ' ') {
			// The word fits and only the space after it overruns: the word stays on this line and the space, which
			// would start the next one, is dropped. (Main committed the line before the word here and started the next
			// line after the space, which lost the word.)
			add_line(out, text, line_start, word_width, word_length);
			if (out.count == kWrapMaxLines) {
				break;
			}
			word_start = line_start = space + 1;
			line_width = 0;
			line_length = 0;
			char_spacing = 0;
		}
		else if (line_length_before_this_word <= 0) {
			// The word alone is wider than the line: it is split, keeping on this line the part that fits (at least one
			// character, so the wrap always advances). Main reported the line at the full width here; this reports the
			// part's own width.
			const int32_t length = word_length > 0 ? word_length : 1;
			const int32_t width = word_length > 0 ? word_width : std::min(line_width, max_width_px);
			add_line(out, text, line_start, width, length);
			if (out.count == kWrapMaxLines) {
				break;
			}
			word_start = line_start = line_start + static_cast<size_t>(length);
			line_width = 0;
			line_length = 0;
			char_spacing = 0;
		}
		else {
			line_width_before_this_word -= char_spacing;
			add_line(out, text, line_start, line_width_before_this_word, line_length_before_this_word);
			if (out.count == kWrapMaxLines) {
				break;
			}
			line_start = word_start; // the whole word moves down
			line_width = 0;
			line_length = 0;
			char_spacing = 0;
		}
	}

	return out;
}

} // namespace deluge::ui::widgets::core
