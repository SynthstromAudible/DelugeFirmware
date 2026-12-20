#include "ui/widgets/core/text_wrap.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

import deluge.ui.gfx.oled.font;

using deluge::ui::gfx::oled::FontId;
using deluge::ui::widgets::core::kWrapMaxLines;
using deluge::ui::widgets::core::wrap_lines;
using deluge::ui::widgets::core::WrappedLines;

// Properties of the popup line breaker that hold whatever the glyph widths are: no character is lost or reordered,
// every line fits when no word is wider than the line, a word wider than the line is split across lines, a newline
// always ends a line, and the line count is capped.

namespace {

constexpr int32_t kPopupWidth = 116;

/// The text with its separators removed: the letters a wrap must keep, in order.
std::string letters(std::string_view text) {
	std::string out;
	for (const char c : text) {
		if (c != ' ' && c != '_' && c != '\n') {
			out.push_back(c);
		}
	}
	return out;
}

/// Every line's letters, joined in order.
std::string letters_of(const WrappedLines& w) {
	std::string out;
	for (uint8_t i = 0; i < w.count; ++i) {
		out += letters(w.lines[i]);
	}
	return out;
}

WrappedLines wrap_popup(std::string_view text) {
	return wrap_lines(text, kPopupWidth, 19, FontId::Apple7Padded);
}

} // namespace

// clang-format off
describe text_wrap_behaviour("ui::widgets::core::wrap_lines", $ {
	it("keeps every letter of a sentence, in order, across its lines", _ {
		const std::string_view text = "the quick brown fox jumps over the lazy dog, again and again";
		const WrappedLines w = wrap_popup(text);
		expect(w.count).to_be_less_than(kWrapMaxLines);
		expect(letters_of(w)).to_equal(letters(text));
	});

	it("fits every line in the width when no word is wider than the width", _ {
		const WrappedLines w = wrap_popup("the quick brown fox jumps over the lazy dog, again and again");
		for (uint8_t i = 0; i < w.count; ++i) {
			to_be_at_most(expect(w.widths[i]), kPopupWidth);
		}
	});

	it("reports the widest of its lines as the longest", _ {
		const WrappedLines w = wrap_popup("the quick brown fox jumps over the lazy dog, again and again");
		int32_t widest = 0;
		for (uint8_t i = 0; i < w.count; ++i) {
			widest = w.widths[i] > widest ? w.widths[i] : widest;
		}
		expect(w.longest).to_equal(widest);
	});

	it("never starts a line with the separator it broke at", _ {
		const WrappedLines w = wrap_popup("the quick brown fox jumps over the lazy dog, again and again");
		for (uint8_t i = 1; i < w.count; ++i) {
			expect(w.lines[i].starts_with(' ')).to_be_false();
		}
	});

	it("ends a line at every newline, whatever the width", _ {
		const WrappedLines w = wrap_popup("one\ntwo\nthree");
		expect(int{w.count}).to_equal(3);
		expect(letters(w.lines[0])).to_equal(std::string{"one"});
		expect(letters(w.lines[1])).to_equal(std::string{"two"});
		expect(letters(w.lines[2])).to_equal(std::string{"three"});
	});

	it("returns a short text as one line holding all of it", _ {
		const WrappedLines w = wrap_popup("hi");
		expect(int{w.count}).to_equal(1);
		expect(letters(w.lines[0])).to_equal(std::string{"hi"});
		expect(w.longest).to_equal(w.widths[0]);
	});

	it("splits a word wider than the line across lines, keeping every letter and fitting every line", _ {
		const std::string_view text = "so abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz ok";
		const WrappedLines w = wrap_popup(text);
		expect(int{w.count}).to_be_greater_than(2);
		expect(int{w.count}).to_be_less_than(int{kWrapMaxLines});
		expect(letters_of(w)).to_equal(letters(text));
		for (uint8_t i = 0; i < w.count; ++i) {
			expect(w.lines[i].empty()).to_be_false();
			to_be_at_most(expect(w.widths[i]), kPopupWidth);
		}
	});

	it("stops at the line cap and never reports more lines than it", _ {
		std::string text;
		for (int32_t i = 0; i < 12; ++i) {
			text += "a\n";
		}
		const WrappedLines w = wrap_popup(text);
		expect(int{w.count}).to_equal(int{kWrapMaxLines});
		for (uint8_t i = 0; i < w.count; ++i) {
			expect(letters(w.lines[i])).to_equal(std::string{"a"});
		}
	});
});
// clang-format on

DELUGE_SPEC(text_wrap_behaviour_spec, text_wrap_behaviour)
