#include "support/frames.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.oled.canvas;
import deluge.ui.gfx.oled.font;
import deluge.ui.widgets.core.blink;
import deluge.ui.widgets.core.metrics;
import deluge.ui.widgets.core.response;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.core.style;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.list;
import deluge.ui.widgets.oled.value_steps;
import deluge.ui.widgets.oled.values;

using namespace deluge::ui;
using namespace deluge::ui::widgets::oled;
using deluge::ui::gfx::oled::BorderRadius;
using deluge::ui::gfx::oled::kTextHugeSizeY;
using deluge::ui::gfx::oled::kTextHugeSpacingX;
using deluge::ui::gfx::oled::kTextSpacingX;
using deluge::ui::gfx::oled::kTextSpacingY;
using deluge::ui::gfx::oled::Rect;
namespace uitest = deluge::ui::test;

// Every widget below is pinned three ways at once. First as individual canvas coordinates read
// off the legacy renderers -- `Integer::drawInteger` / `Integer::drawPixelsForOled` /
// `IntegerWithOff::drawPixelsForOled`, `Decimal::drawPixelsForOled` plus `OLED::setupBlink`,
// `Toggle::drawPixelsForOled` and `Selection::drawPixelsForOled` -- so a port that merely agrees
// with itself fails. Second as byte-for-byte equality with those legacy call sequences replayed
// onto a second canvas of the same geometry through the raw gfx Canvas, with every legacy magic
// number spelled as a literal (18/20 for the huge font's textWidth/textHeight, 9 for the
// half-width period, 20 and 41/42 for Decimal's canvas-absolute rows, 14/15 for the menu base-y,
// 6/9 for the Apple font) rather than borrowed from the constants the port itself lays out with.
// Third, for one scene per widget, as a golden PBM. Both shipped geometries are covered for each
// widget.
//
// Points where the legacy behaviour is easy to get wrong, so worth stating explicitly:
//
//  - `show_toggle` reads no turn (`step_toggle` is the turn's arithmetic, in `value_steps_spec`). A select press
//    does not flip it. The two-row screen only exists while the Toggle is the
//    current menu item (`Toggle::shouldEnterSubmenu()` is false, so no submenu navigation can
//    enter it), and on that branch `Toggle::selectButtonPress` returns nullptr without touching
//    the value, and the scene goes up one level. `toggleValue()` is the *submenu row* branch,
//    reached only when a Toggle is drawn as a row inside a Submenu. So a press reports `entered`
//    and leaves `changed` false, and the scene navigates.
//  - The decimal cursor is dark on the first frame: `setupBlink(..., shouldBlinkImmediately)` is
//    called with false from a plain redraw and only inverts the band one `kFlashTime` later (via
//    `performBlink`). Only a horizontal-encoder cursor move passes true and lights it at once.
//  - `show_int`'s huge digits ink canvas rows 23..42 on the 48-row panel (kValueY 18 +
//    visible_top 5, kTextHugeSizeY tall) -- with row 22 and row 43 dark on both sides.
//    `show_decimal`'s do NOT: legacy Decimal draws at a canvas-absolute y of 20 with no
//    `OLED_MAIN_TOPMOST_PIXEL` term, so its digits ink rows 20..39 on *both* panels and the cursor
//    sits at rows 41..42 on both. Asserted at both geometries.
//  - Every widget takes a `Rect`. The rect that reproduces legacy is `f.bounds()` for
//    `show_int`/`show_decimal` and `menu_rect(f)` for `show_enum`/`show_toggle`; every golden below
//    uses it, and "lays out relative to the rect" pins what a different rect does -- including
//    `show_decimal`'s y staying canvas-absolute.

namespace {

/// @brief `show_range`'s formatter for a plain integer -- the spec's own `intToString`, written out
///        rather than borrowed from the port, so a broken `int_to_string` cannot make both sides
///        agree.
std::string_view fmt_int(int32_t value, const void* /*hook_ctx*/, std::span<char> scratch) {
	char digits[12];
	size_t d = 0;
	uint32_t magnitude = value < 0 ? static_cast<uint32_t>(-static_cast<int64_t>(value)) : static_cast<uint32_t>(value);
	do {
		digits[d++] = static_cast<char>('0' + (magnitude % 10));
		magnitude /= 10;
	} while (magnitude != 0);
	size_t len = 0;
	if (value < 0 && len < scratch.size()) {
		scratch[len++] = '-';
	}
	while (d > 0 && len < scratch.size()) {
		scratch[len++] = digits[--d];
	}
	return std::string_view{scratch.data(), len};
}

/// @brief A note-letter formatter, standing in for `KeyRange::getText`. Deliberately unrelated to
///        the port's own `format_range_key`: the point of the example that uses it is that the
///        widget lays out on whatever lengths the *caller's* formatter returns.
/// @p hook_ctx, when set, is a `bool` saying whether a black key is spelled as the sharp of the letter below (the
/// default) or the flat of the letter above, written `b`.
std::string_view fmt_note(int32_t value, const void* hook_ctx, std::span<char> scratch) {
	static constexpr char kSharpLetters[] = "CCDDEFFGGAAB";
	static constexpr char kFlatLetters[] = "CDDEEFGGAABB";
	static constexpr bool kBlack[] = {false, true, false, true, false, false, true, false, true, false, true, false};
	const bool sharps = hook_ctx == nullptr || *static_cast<const bool*>(hook_ctx);
	const int32_t note = value < 0 ? 0 : (value > 11 ? 11 : value);
	size_t len = 0;
	if (len < scratch.size()) {
		scratch[len++] = sharps ? kSharpLetters[note] : kFlatLetters[note];
	}
	if (kBlack[note] && len < scratch.size()) {
		scratch[len++] = sharps ? '#' : 'b';
	}
	return std::string_view{scratch.data(), len};
}

/// @brief What a scene does before `show_range`: spell both ends through @p fmt, leaving the upper text empty when no
///        edge is selected and the ends are equal (`mayShowJustOne`).
widgets::core::Response draw_range_ends(OledFrame& f, Rect rect, int32_t lower, int32_t upper, RangeEdge edge,
                                        RangeFormatFn fmt, const void* hook_ctx = nullptr, bool focused = true) {
	char lower_buf[kRangeTextMax];
	char upper_buf[kRangeTextMax];
	const std::string_view lower_text = fmt(lower, hook_ctx, std::span{lower_buf});
	const std::string_view upper_text =
	    (edge == RangeEdge::Off && lower == upper) ? std::string_view{} : fmt(upper, hook_ctx, std::span{upper_buf});
	return show_range(f, rect, edge, lower_text, upper_text, focused);
}

} // namespace

// clang-format off
describe values_w("ui::widgets::oled::values", $ {

	// ---------------------------------------------------------------- show_int

	it("draws the legacy huge centred integer at both geometries", _ {
		uitest::Rig48 r;
		int32_t value = 42;
		const widgets::core::Response resp = show_int(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 128}, IntLook{});
		expect(resp.focused).to_be_true();
		expect(resp.changed).to_be_false();

		// drawInteger(kTextHugeSpacingX, kTextHugeSizeY, 18) -> drawStringCentred(buffer, 18 +
		// OLED_MAIN_TOPMOST_PIXEL, 18, 20). 18 + 5 = 23, so the glyphs ink canvas rows 23..42 and
		// nothing above or below.
		for (int x = 0; x < 128; x++) {
			expect(r.lit(x, 22)).to_be_false();
			expect(r.lit(x, 43)).to_be_false();
		}
		bool any_row[20] = {};
		for (int y = 23; y <= 42; y++) {
			for (int x = 0; x < 128; x++) {
				any_row[y - 23] = any_row[y - 23] || r.lit(x, y);
			}
		}
		for (bool row : any_row) {
			expect(row).to_be_true();          // every one of the 20 rows carries ink
		}
		// drawStringCentred starts "42" at 64 - (width >> 1) = 47; the '4' inks from column 48 and,
		// kerned one pixel away from it, the '2' ends at column 80.
		expect(r.lit(56, 23)).to_be_true();
		expect(r.lit(48, 38)).to_be_true();
		expect(r.lit(80, 42)).to_be_true();
		expect(r.lit(81, 42)).to_be_false();

		r.reference.draw_string_centred("42", 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/int_value_42_48.pbm", r.pbm());

		// The 64-row panel has no hidden rows, so the same kValueY lands at canvas row 18.
		uitest::Rig64 r64;
		int32_t v64 = 42;
		show_int(r64.frame, r64.frame.bounds(), v64, Range{.min = 0, .max = 128}, IntLook{});
		expect(r64.lit(56, 18)).to_be_true();
		expect(r64.lit(48, 33)).to_be_true();
		for (int x = 0; x < 128; x++) {
			expect(r64.lit(x, 17)).to_be_false();
			expect(r64.lit(x, 38)).to_be_false();
		}
		r64.reference.draw_string_centred("42", 18 + 0, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
	});

	it("draws a continuous integer in the Big face over main's value bar", _ {
		// `IntegerContinuous::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/integer.cpp`):
		// `drawInteger(kTextBigSpacingX, kTextBigSizeY, 15)` then `drawHorizontalBar(35, 10)`
		// (`origin/main:src/deluge/gui/menu_item/number.cpp`, height 8), the bar at a canvas-absolute row with no
		// `OLED_MAIN_TOPMOST_PIXEL` term.
		const auto legacy_bar = [](deluge::ui::gfx::oled::Canvas& c, int32_t value, int32_t min, int32_t max) {
			const int32_t left_most = 10 + 2;
			const int32_t right_most = 128 - 10 - 3;
			if (min == 0 && value == 0) {
				c.draw_rectangle_rounded(left_most, 35, right_most - 1, 35 + 8);
				return;
			}
			const float range = static_cast<float>(max - min);
			const int32_t width = right_most - left_most;
			const auto pos = static_cast<int32_t>((static_cast<float>(value - min) / range) * width);
			const auto zero = static_cast<int32_t>((static_cast<float>(-min) / range) * width);
			if (pos == zero) {
				c.invert_area(left_most + zero, 1, 36, 42);
			}
			else if (pos < zero) {
				c.invert_area(left_most + pos, zero - pos, 36, 42);
			}
			else {
				c.invert_area(left_most + zero, pos - zero, 36, 42);
			}
			c.draw_rectangle_rounded(left_most, 35, right_most - 1, 35 + 8);
		};

		uitest::Rig48 r;
		int32_t value = 28;
		show_int(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 50}, IntLook{.continuous = true});
		r.reference.draw_string_centred("28", 15 + 5, deluge::ui::gfx::oled::FontId::MetricBold13);
		legacy_bar(r.reference, 28, 0, 50);
		expect(r.pbm()).to_equal(r.reference_pbm());

		expect(r.lit(12, 35)).to_be_false(); // the rounded corner

		// Zero on a 0-based range is the outline alone; a bipolar range fills from its middle.
		uitest::Rig48 zero;
		int32_t z = 0;
		show_int(zero.frame, zero.frame.bounds(), z, Range{.min = 0, .max = 50}, IntLook{.continuous = true});
		zero.reference.draw_string_centred("0", 15 + 5, deluge::ui::gfx::oled::FontId::MetricBold13);
		legacy_bar(zero.reference, 0, 0, 50);
		expect(zero.pbm()).to_equal(zero.reference_pbm());

		uitest::Rig48 pan;
		int32_t left = -12;
		show_int(pan.frame, pan.frame.bounds(), left, Range{.min = -32, .max = 32}, IntLook{.continuous = true});
		pan.reference.draw_string_centred("-12", 15 + 5, deluge::ui::gfx::oled::FontId::MetricBold13);
		legacy_bar(pan.reference, -12, -32, 32);
		expect(pan.pbm()).to_equal(pan.reference_pbm());

		// The 64-row panel's branch (`IntegerContinuous::drawPixelsForOled` in
		// `origin/main:src/deluge/gui/menu_item/integer.cpp`) asks `drawInteger(13, 15, 20)` for a height with no font,
		// which garbles the glyphs; the port draws the huge face cleanly at row 20, with
		// the bar inverted over the digits it overlaps.
		uitest::Rig64 tall;
		int32_t t = 28;
		show_int(tall.frame, tall.frame.bounds(), t, Range{.min = 0, .max = 50}, IntLook{.continuous = true});
		tall.reference.draw_string_centred("28", 20, deluge::ui::gfx::oled::FontId::MetricBold20);
		legacy_bar(tall.reference, 28, 0, 50);
		expect(tall.pbm()).to_equal(tall.reference_pbm());

		// With rounded corners off the outline is `drawRectangleRounded`'s square arm, `drawRectangle`.
		uitest::Rig48 square;
		widgets::core::Style square_style = square.style;
		square_style.rounded = false;
		OledFrame square_frame = root_frame(square.canvas, square_style, square.ctx);
		int32_t sq = 0;
		show_int(square_frame, square_frame.bounds(), sq, Range{.min = 0, .max = 50}, IntLook{.continuous = true});
		expect(square.lit(12, 35)).to_be_true();
		expect(square.lit(114, 43)).to_be_true();
		expect(r.lit(12, 35)).to_be_false();
	});

	it("draws OFF at zero only with off_at_zero", _ {
		uitest::Rig48 r;
		int32_t value = 0;
		show_int(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 128}, IntLook{.off_at_zero = true});
		// IntegerWithOff::drawPixelsForOled: drawStringCentred("OFF", 18 + OLED_MAIN_TOPMOST_PIXEL,
		// kTextHugeSpacingX, kTextHugeSizeY) -- same band, and the unit is not appended. "OFF" is 51px wide, so it starts at 64 - 25 = 39 and inks 40..87.
		expect(r.lit(40, 32)).to_be_true();
		expect(r.lit(87, 26)).to_be_true();
		expect(r.lit(39, 32)).to_be_false();
		r.reference.draw_string_centred("OFF", 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());

		// Without the flag the same zero is a digit.
		uitest::Rig48 plain;
		int32_t zero = 0;
		show_int(plain.frame, plain.frame.bounds(), zero, Range{.min = 0, .max = 128}, IntLook{});
		plain.reference.draw_string_centred("0", 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(plain.pbm()).to_equal(plain.reference_pbm());
	});

	it("appends up to four characters of the unit", _ {
		uitest::Rig48 r;
		int32_t value = 7;
		show_int(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 128}, IntLook{.unit = "ms"});
		r.reference.draw_string_centred("7ms", 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);   // the unit is appended to the digits
		expect(r.pbm()).to_equal(r.reference_pbm());

		uitest::Rig48 long_unit;
		int32_t v = 7;
		show_int(long_unit.frame, long_unit.frame.bounds(), v, Range{.min = 0, .max = 128}, IntLook{.unit = "ABCDEFG"});
		long_unit.reference.draw_string_centred("7ABCD", 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20); // strncat(..., 4)
		expect(long_unit.pbm()).to_equal(long_unit.reference_pbm());
	});

	// ------------------------------------------------------------ show_decimal

	it("draws the legacy decimal at its canvas-absolute rows on both panels", _ {
		uitest::Rig48 r;
		int32_t value = 1234;
		int8_t edit_pos = 0;
		widgets::core::Blink blink;
		r.input.now_ms = 0;
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink, DecimalTick{});

		// Legacy Decimal draws at a literal y of 20 -- canvas rows, with no OLED_MAIN_TOPMOST_PIXEL
		// term anywhere in the routine. 18*4 + 9 = 81 wide, so (128 - 81) >> 1 = 23: "12" at
		// 23..58, "." at 59..67, "34" at 68..103.
		for (int x = 0; x < 128; x++) {
			expect(r.lit(x, 19)).to_be_false();
			expect(r.lit(x, 40)).to_be_false();
		}
		expect(r.lit(33, 20)).to_be_true();    // top of the '1'
		expect(r.lit(98, 20)).to_be_true();    // top of the '4'
		expect(r.lit(63, 34)).to_be_true();    // the period, half a digit wide at 59..67
		expect(r.lit(63, 20)).to_be_false();

		// setupBlink is armed but has not fired: shouldBlinkImmediately is false on a plain
		// redraw, so the band stays dark for one kFlashTime.
		for (int x = 0; x < 128; x++) {
			expect(r.lit(x, 41)).to_be_false();
			expect(r.lit(x, 42)).to_be_false();
		}
		expect(r.gate.next_deadline().has_value()).to_be_true();
		expect(*r.gate.next_deadline()).to_equal(uint32_t(widgets::core::kFlashTime));

		// One half-period later performBlink inverts the band: x = ourDigitStartX + 1 = 87,
		// width digitWidth - 2 = 16, rows 41..42 inclusive. The shell wakes on the deadline and
		// consumes it first -- RepaintGate keeps the *earliest* request until needs_frame()
		// clears it, so without this the deadline below would still read 110.
		expect(r.gate.needs_frame(widgets::core::kFlashTime, false, false)).to_be_true();
		r.input.now_ms = widgets::core::kFlashTime;
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink, DecimalTick{});
		expect(r.lit(86, 41)).to_be_false();
		expect(r.lit(87, 41)).to_be_true();
		expect(r.lit(102, 42)).to_be_true();
		expect(r.lit(103, 42)).to_be_false();
		expect(*r.gate.next_deadline()).to_equal(uint32_t(2 * widgets::core::kFlashTime));

		r.reference.draw_string_fixed_advance("12", 23, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 18, 0, 128);
		r.reference.draw_string_fixed_advance(".", 23 + 2 * 18, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 9, 0, 128);
		r.reference.draw_string_fixed_advance("34", 23 + 2 * 18 + 9, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 18, 0, 128);
		r.reference.invert_area(87, 16, 41, 42);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/decimal_value_12_34_48.pbm", r.pbm());

		// Same absolute rows on the 64-row panel, because the constants are canvas-absolute.
		uitest::Rig64 r64;
		int32_t v64 = 1234;
		int8_t pos64 = 0;
		widgets::core::Blink blink64;
		r64.input.now_ms = 0;
		show_decimal(r64.frame, r64.frame.bounds(), v64, 2, pos64, blink64, DecimalTick{});
		r64.input.now_ms = widgets::core::kFlashTime;
		show_decimal(r64.frame, r64.frame.bounds(), v64, 2, pos64, blink64, DecimalTick{});
		expect(r64.lit(33, 20)).to_be_true();
		expect(r64.lit(87, 41)).to_be_true();
		expect(r64.lit(102, 42)).to_be_true();
		r64.reference.draw_string_fixed_advance("12", 23, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 18, 0, 128);
		r64.reference.draw_string_fixed_advance(".", 23 + 2 * 18, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 9, 0, 128);
		r64.reference.draw_string_fixed_advance("34", 23 + 2 * 18 + 9, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 18, 0, 128);
		r64.reference.invert_area(87, 16, 41, 42);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
	});

	it("zero-pads to places + 1 digits and drops the period at places 0", _ {
		uitest::Rig48 r;
		int32_t value = 5;                     // intToString(5, buffer, 3) == "005"
		int8_t edit_pos = 0;
		widgets::core::Blink blink;
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink, DecimalTick{});
		// 18*3 + 9 = 63 wide -> starts at (128 - 63) >> 1 = 32: "0" at 32..49, "." at 50..58.
		r.reference.draw_string_fixed_advance("0", 32, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 18, 0, 128);
		r.reference.draw_string_fixed_advance(".", 32 + 18, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 9, 0, 128);
		r.reference.draw_string_fixed_advance("05", 32 + 18 + 9, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 18, 0, 128);
		expect(r.pbm()).to_equal(r.reference_pbm());

		uitest::Rig48 whole;
		int32_t v = 42;
		int8_t pos = 0;
		widgets::core::Blink b;
		show_decimal(whole.frame, whole.frame.bounds(), v, 0, pos, b, DecimalTick{});
		// places 0 skips the whole period branch: 18*2 = 36 wide, at 46.
		whole.reference.draw_string_fixed_advance("42", 46, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 18, 0, 128);
		expect(whole.pbm()).to_equal(whole.reference_pbm());
	});

	it("moves the cursor with the horizontal encoder and lights it at once", _ {
		const Range range{.min = 0, .max = 9999};
		uitest::Rig48 r;
		int32_t value = 1234;
		int8_t edit_pos = 0;
		widgets::core::Blink blink;
		r.input.now_ms = 5000;
		const int8_t left = -1;                // one place left
		edit_pos = step_decimal_place(edit_pos, left, range);
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink, DecimalTick{.cursor_moved = left != 0});
		expect(int(edit_pos)).to_equal(1);
		// movingCursor -> setupBlink(..., true) inverts immediately: the cursor is one digit
		// (18px) left of where edit_pos 0 put it, i.e. 69..84.
		expect(r.lit(69, 41)).to_be_true();
		expect(r.lit(84, 42)).to_be_true();
		expect(r.lit(85, 41)).to_be_false();
		expect(r.lit(87, 41)).to_be_false();
		expect(*r.gate.next_deadline()).to_equal(uint32_t(5000 + widgets::core::kFlashTime));

		const int8_t right = 1;                // back to the right
		edit_pos = step_decimal_place(edit_pos, right, range);
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink, DecimalTick{.cursor_moved = right != 0});
		expect(int(edit_pos)).to_equal(0);
		expect(r.lit(87, 41)).to_be_true();

		// At the right-hand end a further positive tick does nothing.
		edit_pos = step_decimal_place(edit_pos, right, range);
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink, DecimalTick{.cursor_moved = right != 0});
		expect(int(edit_pos)).to_equal(0);
	});

	it("restarts the blink lit on a horizontal tick that moves nothing", _ {
		// Legacy sets movingCursor after and outside the branch that moves the cursor, so a
		// blocked tick still reaches setupBlink(..., true) and inverts the band at once.
		// Reachable in the default state: getDefaultEditPos is 0, so a rightward tick there
		// moves nothing.
		uitest::Rig48 r;
		int32_t value = 1234;
		int8_t edit_pos = 0;
		widgets::core::Blink blink;
		r.input.now_ms = 5000;
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink, DecimalTick{});
		expect(r.lit(87, 41)).to_be_false();   // plain redraw: dark for the first kFlashTime

		const int8_t right = 1;                // blocked: edit_pos is already 0
		edit_pos = step_decimal_place(edit_pos, right, Range{.min = 0, .max = 9999});
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink, DecimalTick{.cursor_moved = right != 0});
		expect(int(edit_pos)).to_equal(0);
		expect(r.lit(87, 41)).to_be_true();    // ... but the cursor lights anyway
		expect(r.lit(102, 42)).to_be_true();
		expect(r.lit(86, 41)).to_be_false();

		// And the other blocked branch: a negative tick when the next place up leaves the range
		// (numberEditSize * 10 <= max; 10^2 * 10 > 99).
		uitest::Rig48 small;
		int32_t v = 42;
		int8_t pos = 2;
		widgets::core::Blink b;
		small.input.now_ms = 5000;
		const int8_t left = -1;
		pos = step_decimal_place(pos, left, Range{.min = 0, .max = 99});
		show_decimal(small.frame, small.frame.bounds(), v, 2, pos, b, DecimalTick{.cursor_moved = left != 0});
		expect(int(pos)).to_equal(2);
		// "042" is 3 digits + period = 63px wide, centred at x 32; edit_pos 2 puts the cursor
		// under the leading digit at 32..49, so the band is 33..48.
		expect(small.lit(33, 41)).to_be_true();
		expect(small.lit(48, 42)).to_be_true();
		expect(small.lit(32, 41)).to_be_false();
	});

	it("draws a drawInteger label where the digits go, in their face, keeping the continuous bar", _ {
		// `arpeggiator::Rhythm::drawInteger` inside `IntegerContinuous::drawPixelsForOled`: the label takes the digits'
		// place and the bar is drawn as for any continuous value. So "7ms" as a label draws exactly as 7 with unit "ms".
		uitest::Rig48 labelled;
		show_int(labelled.frame, labelled.frame.bounds(), 7, Range{.min = 0, .max = 50},
		         IntLook{.continuous = true, .label_in_digits = true, .label = "7ms"});
		uitest::Rig48 digits;
		show_int(digits.frame, digits.frame.bounds(), 7, Range{.min = 0, .max = 50},
		         IntLook{.unit = "ms", .continuous = true});
		expect(labelled.pbm()).to_equal(digits.pbm());
	});

	it("draws a named decimal as its word with no cursor, and keeps the cursor on a value it does not name", _ {
		// `cv::Volts::drawPixelsForOled`: drawStringCentred("Hz/V", 20, kTextHugeSpacingX, kTextHugeSizeY), no
		// setupBlink; `horizontalEncoderAction` returns at 0. The caller names the value (here 0) and so does not
		// move the cursor for a tick on it.
		const Range range{.min = 0, .max = 200};
		uitest::Rig48 r;
		int32_t value = 0;
		int8_t edit_pos = 1;
		widgets::core::Blink blink;
		const int8_t left = -1;
		const bool named = value == 0;
		if (!named) {
			edit_pos = step_decimal_place(edit_pos, left, range);
		}
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink,
		             DecimalTick{.cursor_moved = left != 0 && !named}, "Hz/V");
		expect(int(edit_pos)).to_equal(1);
		r.reference.draw_string_centred("Hz/V", 20, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());

		uitest::Rig48 moved;
		int32_t five = 5;
		const bool five_named = five == 0;
		if (!five_named) {
			edit_pos = step_decimal_place(edit_pos, left, range);
		}
		show_decimal(moved.frame, moved.frame.bounds(), five, 2, edit_pos, blink,
		             DecimalTick{.cursor_moved = left != 0 && !five_named});
		expect(int(edit_pos)).to_equal(2);     // a value the word does not name has its cursor
	});

	it("does not light the blink for a tick on a named value, even when the same frame's turn unnames it", _ {
		// Main: `Volts::horizontalEncoderAction` does nothing at 0 (no movingCursor); the select turn that follows
		// restarts the blink dark. A tick on a named value is not a cursor move.
		const Range range{.min = 0, .max = 200};
		uitest::Rig48 r;
		int32_t value = 0;
		int8_t edit_pos = 1;
		widgets::core::Blink blink;
		r.input.now_ms = 5000;
		const bool named = value == 0;         // named before the turn
		const int8_t left = -1;
		value = step_decimal(value, 1, range, edit_pos, false);
		const bool still_named = value == 0;
		show_decimal(r.frame, r.frame.bounds(), value, 2, edit_pos, blink,
		             DecimalTick{.cursor_moved = left != 0 && !named, .value_changed = true},
		             still_named ? std::string_view{"Hz/V"} : std::string_view{});
		expect(value).to_equal(10);
		expect(int(edit_pos)).to_equal(1);
		expect(widgets::core::blink_lit(blink, 5000)).to_be_false();
	});

	// --------------------------------------------------------------- show_enum

	it("windows six names around the current one", _ {
		const std::string_view names[] = {"AAA", "BBB", "CCC", "DDD", "EEE", "FFF"};
		uitest::Rig48 r;
		int32_t index = 4;
		widgets::core::ListState st;
		widgets::core::ScrollText sc;
		const widgets::core::Response resp = show_enum(r.frame, menu_rect(r.frame), index, names, st, sc);
		expect(resp.changed).to_be_false();
		// Selection's window rule over kOLEDMenuNumOptionsVisible = 3: nBefore 3, nAfter 2, pos 1
		// -> first visible name is index 3.
		expect(st.scroll).to_equal(int16_t(3));
		expect(st.cursor).to_equal(int16_t(4));
		expect(st.rows_last).to_equal(int16_t(6));

		// Rows at the legacy base-y (14 + OLED_MAIN_TOPMOST_PIXEL = 19), kTextSpacingY apart,
		// with the selected one inverted and its four corners rounded off.
		expect(r.lit(0, 28)).to_be_false();    // top-left corner of the highlight
		expect(r.lit(0, 29)).to_be_true();     // ... the edge one row in is lit
		expect(r.lit(127, 32)).to_be_true();
		expect(r.lit(0, 27)).to_be_false();    // the unhighlighted row above stays dark at x 0
		for (int o = 0; o < 3; o++) {
			r.reference.draw_string(names[3 + o], kTextSpacingX, 19 + 9 * o, deluge::ui::gfx::oled::FontId::Apple7Padded);
		}
		r.reference.invert_area_rounded(0, 128, 28, 36, BorderRadius::Small, true);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/enum_value_window_48.pbm", r.pbm());

		// Five rows fit on the 64-row panel, so the same index 4 windows differently:
		// nBefore 4, nAfter 2 -> tail 2, pos 3, first visible name is index 1.
		uitest::Rig64 r64;
		int32_t i64 = 4;
		widgets::core::ListState st64;
		widgets::core::ScrollText sc64;
		show_enum(r64.frame, menu_rect(r64.frame), i64, names, st64, sc64);
		expect(st64.scroll).to_equal(int16_t(1));
		for (int o = 0; o < 5; o++) {
			r64.reference.draw_string(names[1 + o], kTextSpacingX, 15 + 9 * o, deluge::ui::gfx::oled::FontId::Apple7Padded);
		}
		r64.reference.invert_area_rounded(0, 128, 15 + 27, 15 + 27 + 8, BorderRadius::Small, true);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
	});

	it("keeps a long list off the stack", _ {
		// Only the visible window is materialised, so a list far longer than kMaxWindowRows
		// renders (and windows) exactly as a short one does.
		std::string_view names[200];
		for (auto& n : names) {
			n = "XX";
		}
		names[100] = "HERE";
		uitest::Rig48 r;
		int32_t index = 100;
		widgets::core::ListState st;
		widgets::core::ScrollText sc;
		show_enum(r.frame, menu_rect(r.frame), index, names, st, sc);
		expect(st.scroll).to_equal(int16_t(99));
		expect(st.rows_last).to_equal(int16_t(200));
		r.reference.draw_string("XX", kTextSpacingX, 19, deluge::ui::gfx::oled::FontId::Apple7Padded);
		r.reference.draw_string("HERE", kTextSpacingX, 28, deluge::ui::gfx::oled::FontId::Apple7Padded);
		r.reference.draw_string("XX", kTextSpacingX, 37, deluge::ui::gfx::oled::FontId::Apple7Padded);
		r.reference.invert_area_rounded(0, 128, 28, 36, BorderRadius::Small, true);
		expect(r.pbm()).to_equal(r.reference_pbm());

		// Both ends, where Selection's pos/tail rule switches branches: at the head nBefore < pos
		// pulls pos to 0, at the tail nAfter < tail pulls the window flush against the end.
		uitest::Rig48 head;
		int32_t first = 0;
		widgets::core::ListState head_st;
		widgets::core::ScrollText head_sc;
		show_enum(head.frame, menu_rect(head.frame), first, names, head_st, head_sc);
		expect(head_st.scroll).to_equal(int16_t(0));

		uitest::Rig48 tail;
		int32_t last = 199;
		widgets::core::ListState tail_st;
		widgets::core::ScrollText tail_sc;
		show_enum(tail.frame, menu_rect(tail.frame), last, names, tail_st, tail_sc);
		expect(tail_st.scroll).to_equal(int16_t(197));
		tail.reference.draw_string("XX", kTextSpacingX, 19, deluge::ui::gfx::oled::FontId::Apple7Padded);
		tail.reference.draw_string("XX", kTextSpacingX, 28, deluge::ui::gfx::oled::FontId::Apple7Padded);
		tail.reference.draw_string("XX", kTextSpacingX, 37, deluge::ui::gfx::oled::FontId::Apple7Padded);
		tail.reference.invert_area_rounded(0, 128, 37, 45, BorderRadius::Small, true);
		expect(tail.pbm()).to_equal(tail.reference_pbm());
	});

	it("lays out relative to the rect it is given", _ {
		// Every golden above uses the rect that reproduces legacy -- f.bounds() for the two
		// number widgets (legacy centred over the panel and measured its 18 from the panel top)
		// and menu_rect(f) for the two list widgets (legacy's base-y). A different rect moves the
		// widget by exactly that rect's offset, except show_decimal's two y constants, which are
		// canvas-absolute in legacy and stay put.
		uitest::Rig48 r;
		int32_t value = 42;
		show_int(r.frame, Rect{0, 5, 64, 38}, value, Range{.min = 0, .max = 128}, IntLook{});
		// Centred over 64px at local y 5 + kValueY = 23, i.e. canvas row 28.
		r.reference.draw_string_centred("42", 5 + 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20, 32);
		expect(r.pbm()).to_equal(r.reference_pbm());

		uitest::Rig48 d;
		int32_t dv = 42;
		int8_t pos = 0;
		widgets::core::Blink blink;
		show_decimal(d.frame, Rect{0, 0, 64, 43}, dv, 0, pos, blink, DecimalTick{});
		// x follows the rect -- (64 - 36) >> 1 = 14 -- but y is still the canvas-absolute 20,
		// not rect.y + anything.
		d.reference.draw_string_fixed_advance("42", 14, 20, deluge::ui::gfx::oled::FontId::MetricBold20, 18, 0, 64);
		expect(d.pbm()).to_equal(d.reference_pbm());

		uitest::Rig48 t;
		bool on = true;
		widgets::core::ScrollText sc;
		show_toggle(t.frame, Rect{0, 20, 128, 18}, on, "OFF", "ON", sc);
		// Rows at local 20 and 29, i.e. canvas 25 and 34.
		t.reference.draw_string("OFF", kTextSpacingX, 25, deluge::ui::gfx::oled::FontId::Apple7Padded);
		t.reference.draw_string("ON", kTextSpacingX, 34, deluge::ui::gfx::oled::FontId::Apple7Padded);
		t.reference.invert_area_rounded(0, 128, 34, 42, BorderRadius::Small, true);
		expect(t.pbm()).to_equal(t.reference_pbm());

		const std::string_view names[] = {"AAA", "BBB"};
		uitest::Rig48 e;
		int32_t index = 1;
		widgets::core::ListState st;
		widgets::core::ScrollText esc;
		show_enum(e.frame, Rect{0, 20, 128, 18}, index, names, st, esc);
		e.reference.draw_string("AAA", kTextSpacingX, 25, deluge::ui::gfx::oled::FontId::Apple7Padded);
		e.reference.draw_string("BBB", kTextSpacingX, 34, deluge::ui::gfx::oled::FontId::Apple7Padded);
		e.reference.invert_area_rounded(0, 128, 34, 42, BorderRadius::Small, true);
		expect(e.pbm()).to_equal(e.reference_pbm());
	});

	// ------------------------------------------------------------------- toggle

	it("draws the two legacy toggle rows with the current one highlighted", _ {
		uitest::Rig48 r;
		bool value = true;
		widgets::core::ScrollText sc;
		const widgets::core::Response resp = show_toggle(r.frame, menu_rect(r.frame), value, "OFF", "ON", sc);
		expect(resp.changed).to_be_false();

		// yPixel = 14 + OLED_MAIN_TOPMOST_PIXEL = 19, rows kTextSpacingY apart, drawString at
		// kTextSpacingX, and invertLeftEdgeForMenuHighlighting(0, 128, yPixel, yPixel + 8) on the
		// selected one.
		expect(r.lit(6, 21)).to_be_true();     // the 'O' of the unhighlighted first row
		expect(r.lit(0, 28)).to_be_false();    // rounded corner of the second row's highlight
		expect(r.lit(0, 29)).to_be_true();
		expect(r.lit(127, 36)).to_be_false();  // bottom-right corner
		expect(r.lit(126, 36)).to_be_true();
		r.reference.draw_string("OFF", kTextSpacingX, 19, deluge::ui::gfx::oled::FontId::Apple7Padded);
		r.reference.draw_string("ON", kTextSpacingX, 28, deluge::ui::gfx::oled::FontId::Apple7Padded);
		r.reference.invert_area_rounded(0, 128, 28, 36, BorderRadius::Small, true);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/toggle_on_48.pbm", r.pbm());

		uitest::Rig48 off;
		bool off_value = false;
		widgets::core::ScrollText off_sc;
		show_toggle(off.frame, menu_rect(off.frame), off_value, "OFF", "ON", off_sc);
		off.reference.draw_string("OFF", kTextSpacingX, 19, deluge::ui::gfx::oled::FontId::Apple7Padded);
		off.reference.draw_string("ON", kTextSpacingX, 28, deluge::ui::gfx::oled::FontId::Apple7Padded);
		off.reference.invert_area_rounded(0, 128, 19, 27, BorderRadius::Small, true);
		expect(off.pbm()).to_equal(off.reference_pbm());

		// The 64-row panel puts the same two rows at base-y 15.
		uitest::Rig64 r64;
		bool v64 = true;
		widgets::core::ScrollText sc64;
		show_toggle(r64.frame, menu_rect(r64.frame), v64, "OFF", "ON", sc64);
		r64.reference.draw_string("OFF", kTextSpacingX, 15, deluge::ui::gfx::oled::FontId::Apple7Padded);
		r64.reference.draw_string("ON", kTextSpacingX, 24, deluge::ui::gfx::oled::FontId::Apple7Padded);
		r64.reference.invert_area_rounded(0, 128, 24, 32, BorderRadius::Small, true);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
	});

	// ---------------------------------------------------------------- show_range

	// `Range::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/range.cpp`) is a *different* routine
	// from `Integer::drawPixelsForOled`, and the difference is load-bearing: it centres on
	// `kTextHugeSpacingX * character_count` -- a monospaced width -- where Integer centres on
	// `string_width_px`. For "60" the two agree by luck; for the strings below they do
	// not, which is why each example replays legacy's own `draw_string(buffer, stringStartX, ...)`
	// rather than `draw_string_centred`.

	it("draws just the low end when the ends are equal and no edge is selected", _ {
		uitest::Rig48 r;
		int32_t lower = 120, upper = 120;
		RangeEdge edge = RangeEdge::Off;
		const widgets::core::Response resp = draw_range_ends(r.frame, r.frame.bounds(), lower, upper, edge, fmt_int);
		expect(resp.focused).to_be_true();
		expect(resp.changed).to_be_false();

		// getText's mayShowJustOne arm (`origin/main:src/deluge/gui/menu_item/integer_range.cpp`): rightLength 0, so
		// textLength is 3, stringWidth 54, stringStartX (128 - 54) >> 1 == 37.
		r.reference.draw_string("120", 37, 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_point_48.pbm", r.pbm());

		uitest::Rig64 r64;
		int32_t l64 = 120, u64 = 120;
		RangeEdge e64 = RangeEdge::Off;
		draw_range_ends(r64.frame, r64.frame.bounds(), l64, u64, e64, fmt_int);
		r64.reference.draw_string("120", 37, 18 + 0, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_point_64.pbm", r64.pbm());
	});

	it("draws both ends with a hyphen once they differ, at both geometries", _ {
		uitest::Rig48 r;
		int32_t lower = 90, upper = 150;
		RangeEdge edge = RangeEdge::Off;
		draw_range_ends(r.frame, r.frame.bounds(), lower, upper, edge, fmt_int);
		// leftLength 2 + rightLength 3 + 1 for the '-' == 6; stringWidth 108; startX (128-108)>>1 == 10.
		r.reference.draw_string("90-150", 10, 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_split_48.pbm", r.pbm());

		uitest::Rig64 r64;
		int32_t l64 = 90, u64 = 150;
		RangeEdge e64 = RangeEdge::Off;
		draw_range_ends(r64.frame, r64.frame.bounds(), l64, u64, e64, fmt_int);
		r64.reference.draw_string("90-150", 10, 18 + 0, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_split_64.pbm", r64.pbm());
	});

	it("shows both ends even when they are equal, once an edge is selected", _ {
		// `mayShowJustOne` is `editingRangeEdge == RangeEdit::OFF` (`Range::drawPixelsForOled` in
		// `origin/main:src/deluge/gui/menu_item/range.cpp`), so selecting an edge on a coincident pair reveals the
		// hyphen -- which is how the user sees there are two.
		uitest::Rig48 r;
		int32_t lower = 7, upper = 7;
		RangeEdge edge = RangeEdge::Left;
		draw_range_ends(r.frame, r.frame.bounds(), lower, upper, edge, fmt_int);
		// "7-7": textLength 3, stringWidth 54, startX 37. Left highlight is 1 digit wide from 37.
		r.reference.draw_string("7-7", 37, 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		r.reference.invert_area(37, kTextHugeSpacingX, 18 + 5 - 1, 18 + 5 - 1 + kTextHugeSizeY + 1);
		expect(r.pbm()).to_equal(r.reference_pbm());
	});

	it("inverts the selected end plus one row above and below, at both geometries", _ {
		// `Range::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/range.cpp`): LEFT inverts from stringStartX
		// for leftLength digits; RIGHT inverts backwards from stringEndX for rightLength. The band is
		// `baseY .. baseY + digitHeight + 1` with `baseY` already decremented by one, i.e. digitHeight + 2 rows.
		uitest::Rig48 left;
		int32_t l = 90, u = 150;
		RangeEdge edge = RangeEdge::Left;
		draw_range_ends(left.frame, left.frame.bounds(), l, u, edge, fmt_int);
		left.reference.draw_string("90-150", 10, 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		left.reference.invert_area(10, kTextHugeSpacingX * 2, 18 + 5 - 1, 18 + 5 - 1 + kTextHugeSizeY + 1);
		expect(left.pbm()).to_equal(left.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_left_48.pbm", left.pbm());

		uitest::Rig48 right;
		int32_t l2 = 90, u2 = 150;
		RangeEdge redge = RangeEdge::Right;
		draw_range_ends(right.frame, right.frame.bounds(), l2, u2, redge, fmt_int);
		right.reference.draw_string("90-150", 10, 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		// stringEndX = (128 + 108) >> 1 == 118; the 3-digit right end starts at 118 - 54 == 64.
		right.reference.invert_area(64, kTextHugeSpacingX * 3, 18 + 5 - 1, 18 + 5 - 1 + kTextHugeSizeY + 1);
		expect(right.pbm()).to_equal(right.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_right_48.pbm", right.pbm());

		uitest::Rig64 r64;
		int32_t l64 = 90, u64 = 150;
		RangeEdge e64 = RangeEdge::Right;
		draw_range_ends(r64.frame, r64.frame.bounds(), l64, u64, e64, fmt_int);
		r64.reference.draw_string("90-150", 10, 18 + 0, deluge::ui::gfx::oled::FontId::MetricBold20);
		r64.reference.invert_area(64, kTextHugeSpacingX * 3, 18 + 0 - 1, 18 + 0 - 1 + kTextHugeSizeY + 1);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_right_64.pbm", r64.pbm());
	});

	it("moves nothing across twenty quiet ticks", _ {
		// Nothing here is clock-driven -- there is no scroller and no blink -- so the panel must be
		// byte-identical after twenty input-free ticks, and no repaint may be requested.
		uitest::Rig48 r;
		int32_t lower = 90, upper = 150;
		RangeEdge edge = RangeEdge::Right;
		draw_range_ends(r.frame, r.frame.bounds(), lower, upper, edge, fmt_int);
		const std::string first = r.pbm();
		for (uint32_t t = 1; t <= 20; t++) {
			r.begin_tick(t * 15);
			const widgets::core::Response resp = draw_range_ends(r.frame, r.frame.bounds(), lower, upper, edge, fmt_int);
			expect(resp.changed).to_be_false();
			expect(r.pbm()).to_equal(first);
		}
		expect(lower).to_equal(90);
		expect(upper).to_equal(150);
		expect(static_cast<int>(edge)).to_equal(static_cast<int>(RangeEdge::Right));
	});

	it("spells each end with whatever the caller's formatter says", _ {
		// The `RangeFormatFn` seam: `KeyRange::getText` spells note letters, not digits, and the
		// widget must lay out on the *formatted* lengths -- a two-character end ("C#") is two digit
		// cells wide even though nothing about the value says so.
		uitest::Rig48 r;
		int32_t lower = 1, upper = 4;   // C# and E, in the sharps table
		RangeEdge edge = RangeEdge::Off;
		draw_range_ends(r.frame, r.frame.bounds(), lower, upper, edge, fmt_note);
		// "C#-E": textLength 4, stringWidth 72, startX (128 - 72) >> 1 == 28.
		r.reference.draw_string("C#-E", 28, 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_notes_48.pbm", r.pbm());
	});

	it("gives the caller's formatter the context it was handed", _ {
		// A spelling that reads a setting (`KeyRange`'s sharps or flats) reads it through the context the caller
		// passes: the same two ends spelled as flats.
		uitest::Rig48 r;
		int32_t lower = 1, upper = 4;
		RangeEdge edge = RangeEdge::Off;
		const bool sharps = false;
		draw_range_ends(r.frame, r.frame.bounds(), lower, upper, edge, fmt_note, &sharps);
		// "Db-E": textLength 4, as the sharps' "C#-E" is.
		r.reference.draw_string("Db-E", 28, 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());
	});
	// ------------------------------------------------------------ the draw-only widgets

	it("reads no press when unfocused, and still draws", _ {
		uitest::Rig48 r;
		r.input.select_pressed = true;
		const widgets::core::Response a = show_int(r.frame, r.frame.bounds(), 42, Range{.min = 0, .max = 99}, {}, false);
		expect(a.entered).to_be_false();
		expect(a.focused).to_be_false();
		r.reference.draw_string_centred("42", 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());

		uitest::Rig48 d;
		d.input.select_pressed = true;
		widgets::core::Blink blink;
		const widgets::core::Response b = show_decimal(d.frame, d.frame.bounds(), 1234, 2, 0, blink, DecimalTick{}, {}, false);
		expect(b.entered).to_be_false();
		expect(b.focused).to_be_false();

		uitest::Rig48 g;
		g.input.select_pressed = true;
		g.input.turn = 3;
		g.input.horizontal = 1;
		const widgets::core::Response c = show_range(g.frame, g.frame.bounds(), RangeEdge::Left, "90", "150", false);
		expect(c.entered).to_be_false();
		expect(c.focused).to_be_false();
		expect(g.ctx.claims.turn).to_be_false();
		expect(g.ctx.claims.horizontal).to_be_false();
		g.reference.draw_string("90-150", 10, 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		g.reference.invert_area(10, kTextHugeSpacingX * 2, 18 + 5 - 1, 18 + 5 - 1 + kTextHugeSizeY + 1);
		expect(g.pbm()).to_equal(g.reference_pbm());
	});

	it("reads no gold knob", _ {
		// Main's gold knobs never reach a menu item: `SoundEditor::modEncoderAction` falls through to
		// `View::modEncoderAction`, which edits a param.
		uitest::Rig48 quiet;
		uitest::Rig48 knobbed;
		knobbed.input.edit[0] = 4;
		knobbed.input.edit[1] = 4;
		widgets::core::Blink b1;
		widgets::core::Blink b2;
		show_int(quiet.frame, quiet.frame.bounds(), 42, Range{.min = 0, .max = 99}, IntLook{});
		show_int(knobbed.frame, knobbed.frame.bounds(), 42, Range{.min = 0, .max = 99}, IntLook{});
		expect(knobbed.pbm()).to_equal(quiet.pbm());
		show_decimal(quiet.frame, quiet.frame.bounds(), 1234, 2, 0, b1, DecimalTick{});
		show_decimal(knobbed.frame, knobbed.frame.bounds(), 1234, 2, 0, b2, DecimalTick{});
		show_range(quiet.frame, quiet.frame.bounds(), RangeEdge::Left, "90", "150");
		show_range(knobbed.frame, knobbed.frame.bounds(), RangeEdge::Left, "90", "150");
		expect(knobbed.pbm()).to_equal(quiet.pbm());
		expect(knobbed.ctx.claims.edit0).to_be_false();
		expect(knobbed.ctx.claims.edit1).to_be_false();
	});

	it("reports a select press on the toggle screen and leaves the navigation to the scene", _ {
		// `Toggle::selectButtonPress` on the two-row screen returns nullptr without `toggleValue()`, after which the
		// scene runs goUpOneLevel(); the value is not the widget's to touch.
		uitest::Rig48 r;
		widgets::core::ScrollText sc;
		r.input.select_pressed = true;
		const widgets::core::Response pressed = show_toggle(r.frame, menu_rect(r.frame), false, "OFF", "ON", sc);
		expect(pressed.changed).to_be_false();
		expect(pressed.entered).to_be_true();
	});

	it("draws a value without its turn: show_int leaves the turn unclaimed and reports the press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 turned;
		turned.input.turn = 3;
		turned.input.select_pressed = true;
		show_int(quiet.frame, quiet.frame.bounds(), 42, Range{.min = 0, .max = 99}, IntLook{.unit = "ms"});
		const widgets::core::Response r =
		    show_int(turned.frame, turned.frame.bounds(), 42, Range{.min = 0, .max = 99}, IntLook{.unit = "ms"});
		expect(r.entered).to_be_true();
		expect(turned.ctx.claims.turn).to_be_false();
		expect(turned.pbm()).to_equal(quiet.pbm());

	});

	it("draws a decimal without its turn or its horizontal tick", _ {
		uitest::Rig64 quiet;
		uitest::Rig64 turned;
		widgets::core::Blink b1;
		widgets::core::Blink b2;
		turned.input.turn = 2;
		turned.input.horizontal = 1;
		turned.input.select_pressed = true;
		show_decimal(quiet.frame, quiet.frame.bounds(), 1234, 2, 1, b1, DecimalTick{});
		const widgets::core::Response r = show_decimal(turned.frame, turned.frame.bounds(), 1234, 2, 1, b2, DecimalTick{});
		expect(r.entered).to_be_true();
		expect(turned.ctx.claims.turn).to_be_false();
		expect(turned.ctx.claims.horizontal).to_be_false();
		expect(turned.pbm()).to_equal(quiet.pbm());

	});

	it("draws an enumeration's window without its turn, and reports the press", _ {
		const std::string_view names[] = {"AAA", "BBB", "CCC", "DDD", "EEE", "FFF"};
		uitest::Rig48 quiet;
		uitest::Rig48 turned;
		widgets::core::ListState st1;
		widgets::core::ListState st2;
		widgets::core::ScrollText sc1;
		widgets::core::ScrollText sc2;
		turned.input.turn = 1;
		turned.input.select_pressed = true;
		show_enum(quiet.frame, menu_rect(quiet.frame), 4, names, st1, sc1);
		const widgets::core::Response r = show_enum(turned.frame, menu_rect(turned.frame), 4, names, st2, sc2);
		expect(r.entered).to_be_true();
		expect(turned.ctx.claims.turn).to_be_false();
		expect(turned.pbm()).to_equal(quiet.pbm());
		expect(int32_t{st2.cursor}).to_equal(4);

	});

	it("draws a toggle without its turn, and reports the press", _ {
		uitest::Rig64 quiet;
		uitest::Rig64 turned;
		widgets::core::ScrollText sc1;
		widgets::core::ScrollText sc2;
		turned.input.turn = -1;
		turned.input.select_pressed = true;
		show_toggle(quiet.frame, menu_rect(quiet.frame), true, "OFF", "ON", sc1);
		const widgets::core::Response r = show_toggle(turned.frame, menu_rect(turned.frame), true, "OFF", "ON", sc2);
		expect(r.entered).to_be_true();
		expect(turned.ctx.claims.turn).to_be_false();
		expect(turned.pbm()).to_equal(quiet.pbm());

	});

	it("draws a range from its finished ends without its turn, and reports the press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 turned;
		turned.input.turn = 2;
		turned.input.horizontal = 1;
		turned.input.select_pressed = true;
		show_range(quiet.frame, quiet.frame.bounds(), RangeEdge::Right, "90", "150");
		const widgets::core::Response r = show_range(turned.frame, turned.frame.bounds(), RangeEdge::Right, "90", "150");
		expect(r.entered).to_be_true();
		expect(turned.ctx.claims.turn).to_be_false();
		expect(turned.ctx.claims.horizontal).to_be_false();
		expect(turned.pbm()).to_equal(quiet.pbm());

	});
});
DELUGE_SPEC(values_spec, values_w)
