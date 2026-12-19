#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.oled.font;

using namespace deluge::ui::gfx::oled;

namespace {
// Measured on the base commit with the height-keyed function (heights 10, 9, 10, 13 and 5).
constexpr int32_t kWave7At10 = 51;
constexpr int32_t kWave7At9 = 36;
constexpr int32_t kKernedAt10 = 39;
constexpr int32_t kDigitsAt13 = 41;
constexpr int32_t kSpacedAt5 = 9;
} // namespace

// clang-format off
describe fonts("gfx::oled fonts", $ {
	it("carries each font's legacy height and advance", _ {
		expect(font(FontId::Px5).line_height).to_equal(5);
		expect(font(FontId::Px5).nominal_advance).to_equal(4);
		expect(font(FontId::Apple7).line_height).to_equal(7);
		expect(font(FontId::Apple7).monospaced).to_be_true();
		expect(font(FontId::Apple7Padded).line_height).to_equal(9);
		expect(font(FontId::Apple7Padded).rows).to_equal(7);
		expect(font(FontId::Apple7Padded).y_adjust).to_equal(1);
		expect(font(FontId::MetricBold9).line_height).to_equal(10);
		expect(font(FontId::MetricBold13).nominal_advance).to_equal(11);
		expect(font(FontId::MetricBold13).monospaced).to_be_false();
		expect(font(FontId::MetricBold20).rows).to_equal(20);
	});

	it("measures by font as it measured by legacy height", _ {
		expect(string_width_px("WAVE 7", FontId::MetricBold9)).to_equal(kWave7At10);
		expect(string_width_px("WAVE 7", FontId::Apple7Padded)).to_equal(kWave7At9);
		expect(string_width_px("AY-T.", FontId::MetricBold9)).to_equal(kKernedAt10);
		expect(string_width_px("7461", FontId::MetricBold13)).to_equal(kDigitsAt13);
		expect(string_width_px("a b", FontId::Px5)).to_equal(kSpacedAt5);
	});

	it("steps down to the largest font whose line fits", _ {
		expect(largest_font_within(20)).to_equal(FontId::MetricBold20);
		expect(largest_font_within(19)).to_equal(FontId::MetricBold13);
		expect(largest_font_within(13)).to_equal(FontId::MetricBold13);
		expect(largest_font_within(12)).to_equal(FontId::MetricBold9);
		expect(largest_font_within(10)).to_equal(FontId::MetricBold9);
		expect(largest_font_within(9)).to_equal(FontId::Apple7);
		expect(largest_font_within(7)).to_equal(FontId::Apple7);
		expect(largest_font_within(6)).to_equal(FontId::Px5);
		expect(largest_font_within(0)).to_equal(FontId::Px5);
	});

	it("names the flat sign at the font's code point, which has a glyph", _ {
		expect(static_cast<uint8_t>(kFlatGlyph)).to_equal(0x81);
		expect(glyph_index(static_cast<uint8_t>(kFlatGlyph))).to_be_greater_than(0);
	});

	it("indexes glyphs with lowercase folded onto uppercase", _ {
		expect(glyph_index('A')).to_equal(glyph_index('a'));
		expect(glyph_index(' ')).to_equal(0);
		expect(glyph_index('A')).to_equal('A' - 0x20);
	});
});

DELUGE_SPEC(font_spec, fonts)
