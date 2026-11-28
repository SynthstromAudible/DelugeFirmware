#include "support/frames.h"
#include "ui/widgets/core/blink.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/values.h"
#include "unit/ui/gfx/support/golden.h"

#include "cppspec.hpp"

#include "support/spec_main.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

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
//  - `toggle` does not flip on a turn: `Toggle::selectEncoderAction` is `setValue(offset > 0)`, a
//    turn *selects* the row in its own direction, so turning the same way twice is idempotent.
//  - Nor does a select press flip it. The two-row screen only exists while the Toggle is the
//    current menu item (`Toggle::shouldEnterSubmenu()` is false, so no submenu navigation can
//    enter it), and on that branch `Toggle::selectButtonPress` returns nullptr without touching
//    the value, and the scene goes up one level. `toggleValue()` is the *submenu row* branch,
//    reached only when a Toggle is drawn as a row inside a Submenu. So a press reports `entered`
//    and leaves `changed` false, and the scene navigates.
//  - The decimal cursor is dark on the first frame: `setupBlink(..., shouldBlinkImmediately)` is
//    called with false from a plain redraw and only inverts the band one `kFlashTime` later (via
//    `performBlink`). Only a horizontal-encoder cursor move passes true and lights it at once.
//  - `int_value`'s huge digits ink canvas rows 23..42 on the 48-row panel (kValueY 18 +
//    visible_top 5, kTextHugeSizeY tall) -- with row 22 and row 43 dark on both sides.
//    `decimal_value`'s do NOT: legacy Decimal draws at a canvas-absolute y of 20 with no
//    `OLED_MAIN_TOPMOST_PIXEL` term, so its digits ink rows 20..39 on *both* panels and the cursor
//    sits at rows 41..42 on both. Asserted at both geometries.
//  - Every widget takes a `Rect`. The rect that reproduces legacy is `f.bounds()` for
//    `int_value`/`decimal_value` and `menu_rect(f)` for `enum_value`/`toggle`; every golden below
//    uses it, and "lays out relative to the rect" pins what a different rect does -- including
//    `decimal_value`'s y staying canvas-absolute.

namespace {

/// @brief `range_value`'s formatter for a plain integer -- the spec's own `intToString`, written out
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

} // namespace

// clang-format off
describe values_w("ui::widgets::oled::values", $ {

	// ---------------------------------------------------------------- int_value

	it("draws the legacy huge centred integer at both geometries", _ {
		uitest::Rig48 r;
		int32_t value = 42;
		const widgets::core::Response resp = int_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 128});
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

		r.reference.draw_string_centred("42", 18 + 5, 18, 20);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/int_value_42_48.pbm", r.pbm());

		// The 64-row panel has no hidden rows, so the same kValueY lands at canvas row 18.
		uitest::Rig64 r64;
		int32_t v64 = 42;
		int_value(r64.frame, r64.frame.bounds(), v64, Range{.min = 0, .max = 128});
		expect(r64.lit(56, 18)).to_be_true();
		expect(r64.lit(48, 33)).to_be_true();
		for (int x = 0; x < 128; x++) {
			expect(r64.lit(x, 17)).to_be_false();
			expect(r64.lit(x, 38)).to_be_false();
		}
		r64.reference.draw_string_centred("42", 18 + 0, 18, 20);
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
		int_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 50}, ValueStyle{.continuous = true});
		r.reference.draw_string_centred("28", 15 + 5, 11, 13);
		legacy_bar(r.reference, 28, 0, 50);
		expect(r.pbm()).to_equal(r.reference_pbm());

		expect(r.lit(12, 35)).to_be_false(); // the rounded corner

		// Zero on a 0-based range is the outline alone; a bipolar range fills from its middle.
		uitest::Rig48 zero;
		int32_t z = 0;
		int_value(zero.frame, zero.frame.bounds(), z, Range{.min = 0, .max = 50}, ValueStyle{.continuous = true});
		zero.reference.draw_string_centred("0", 15 + 5, 11, 13);
		legacy_bar(zero.reference, 0, 0, 50);
		expect(zero.pbm()).to_equal(zero.reference_pbm());

		uitest::Rig48 pan;
		int32_t left = -12;
		int_value(pan.frame, pan.frame.bounds(), left, Range{.min = -32, .max = 32}, ValueStyle{.continuous = true});
		pan.reference.draw_string_centred("-12", 15 + 5, 11, 13);
		legacy_bar(pan.reference, -12, -32, 32);
		expect(pan.pbm()).to_equal(pan.reference_pbm());

		// The 64-row panel's branch (`IntegerContinuous::drawPixelsForOled` in
		// `origin/main:src/deluge/gui/menu_item/integer.cpp`) asks `drawInteger(13, 15, 20)` for a height with no font,
		// which garbles the glyphs; the port draws the huge face cleanly at row 20 (DIFFERENCES.md D46, accepted), with
		// the bar inverted over the digits it overlaps.
		uitest::Rig64 tall;
		int32_t t = 28;
		int_value(tall.frame, tall.frame.bounds(), t, Range{.min = 0, .max = 50}, ValueStyle{.continuous = true});
		tall.reference.draw_string_centred("28", 20, 18, 20);
		legacy_bar(tall.reference, 28, 0, 50);
		expect(tall.pbm()).to_equal(tall.reference_pbm());

		// With rounded corners off the outline is `drawRectangleRounded`'s square arm, `drawRectangle`.
		uitest::Rig48 square;
		widgets::core::Style square_style = square.style;
		square_style.rounded = false;
		OledFrame square_frame = root_frame(square.canvas, square_style, square.ctx);
		int32_t sq = 0;
		int_value(square_frame, square_frame.bounds(), sq, Range{.min = 0, .max = 50}, ValueStyle{.continuous = true});
		expect(square.lit(12, 35)).to_be_true();
		expect(square.lit(114, 43)).to_be_true();
		expect(r.lit(12, 35)).to_be_false();
	});

	it("draws OFF at zero only with off_at_zero", _ {
		uitest::Rig48 r;
		int32_t value = 0;
		int_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 128}, ValueStyle{.off_at_zero = true});
		// IntegerWithOff::drawPixelsForOled: drawStringCentred("OFF", 18 + OLED_MAIN_TOPMOST_PIXEL,
		// kTextHugeSpacingX, kTextHugeSizeY) -- same band, and the unit is not appended. "OFF" is 51px wide, so it starts at 64 - 25 = 39 and inks 40..87.
		expect(r.lit(40, 32)).to_be_true();
		expect(r.lit(87, 26)).to_be_true();
		expect(r.lit(39, 32)).to_be_false();
		r.reference.draw_string_centred("OFF", 18 + 5, 18, 20);
		expect(r.pbm()).to_equal(r.reference_pbm());

		// Without the flag the same zero is a digit.
		uitest::Rig48 plain;
		int32_t zero = 0;
		int_value(plain.frame, plain.frame.bounds(), zero, Range{.min = 0, .max = 128});
		plain.reference.draw_string_centred("0", 18 + 5, 18, 20);
		expect(plain.pbm()).to_equal(plain.reference_pbm());
	});

	it("appends up to four characters of the unit", _ {
		uitest::Rig48 r;
		int32_t value = 7;
		int_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 128}, ValueStyle{.unit = "ms"});
		r.reference.draw_string_centred("7ms", 18 + 5, 18, 20);   // the unit is appended to the digits
		expect(r.pbm()).to_equal(r.reference_pbm());

		uitest::Rig48 long_unit;
		int32_t v = 7;
		int_value(long_unit.frame, long_unit.frame.bounds(), v, Range{.min = 0, .max = 128}, ValueStyle{.unit = "ABCDEFG"});
		long_unit.reference.draw_string_centred("7ABCD", 18 + 5, 18, 20); // strncat(..., 4)
		expect(long_unit.pbm()).to_equal(long_unit.reference_pbm());
	});

	it("applies the select turn only when focused and clamps to the range", _ {
		// Main's `Integer::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/integer.cpp`): add, then clamp.
		uitest::Rig48 r;
		int32_t value = 125;
		r.input.turn = 3;
		const widgets::core::Response up = int_value(r.frame, r.frame.bounds(), value, Range{.min = 1, .max = 127});
		expect(value).to_equal(127);
		expect(up.changed).to_be_true();       // getValue() + offset, clamped to maxValue

		const widgets::core::Response at_max = int_value(r.frame, r.frame.bounds(), value, Range{.min = 1, .max = 127});
		expect(value).to_equal(127);            // still clamped
		expect(at_max.changed).to_be_false();

		int32_t low = 1;
		r.input.turn = -3;
		const widgets::core::Response down = int_value(r.frame, r.frame.bounds(), low, Range{.min = 1, .max = 127});
		expect(low).to_equal(1);                // clamps to minValue
		expect(down.changed).to_be_false();

		int32_t unfocused = 125;
		r.input.turn = 3;
		const widgets::core::Response blurred = int_value(r.frame, r.frame.bounds(), unfocused, Range{.min = 1, .max = 127}, {}, false);
		expect(unfocused).to_equal(125);       // the select turn moves only the *focused* value
		expect(blurred.changed).to_be_false();
		expect(blurred.focused).to_be_false();
	});

	it("scales the select turn by 5 while shift is held", _ {
		// `SoundEditor::selectEncoderAction` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) multiplies a
		// non-submenu item's offset by 5 while SHIFT is held.
		uitest::Rig48 r;
		int32_t value = 10;
		r.input.turn = 1;
		r.input.shift = true;
		const widgets::core::Response resp = int_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 1000});
		expect(value).to_equal(15);
		expect(resp.changed).to_be_true();
	});

	it("ignores the gold knobs", _ {
		// Main's gold knobs never reach a menu item: `SoundEditor::modEncoderAction` falls through
		// to `View::modEncoderAction` (`origin/main:src/deluge/gui/views/view.cpp`), which edits a param.
		uitest::Rig48 r;
		int32_t value = 10;
		r.input.edit[0] = 4;
		r.input.edit[1] = 4;
		const widgets::core::Response resp = int_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 1000});
		expect(value).to_equal(10);
		expect(resp.changed).to_be_false();
	});

	// ------------------------------------------------------------ decimal_value

	it("draws the legacy decimal at its canvas-absolute rows on both panels", _ {
		uitest::Rig48 r;
		int32_t value = 1234;
		int8_t edit_pos = 0;
		widgets::core::Blink blink;
		r.input.now_ms = 0;
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);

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
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);
		expect(r.lit(86, 41)).to_be_false();
		expect(r.lit(87, 41)).to_be_true();
		expect(r.lit(102, 42)).to_be_true();
		expect(r.lit(103, 42)).to_be_false();
		expect(*r.gate.next_deadline()).to_equal(uint32_t(2 * widgets::core::kFlashTime));

		r.reference.draw_string("12", 23, 20, 18, 20, 0, 128, true);
		r.reference.draw_string(".", 23 + 2 * 18, 20, 9, 20, 0, 128, true);
		r.reference.draw_string("34", 23 + 2 * 18 + 9, 20, 18, 20, 0, 128, true);
		r.reference.invert_area(87, 16, 41, 42);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/decimal_value_12_34_48.pbm", r.pbm());

		// Same absolute rows on the 64-row panel, because the constants are canvas-absolute.
		uitest::Rig64 r64;
		int32_t v64 = 1234;
		int8_t pos64 = 0;
		widgets::core::Blink blink64;
		r64.input.now_ms = 0;
		decimal_value(r64.frame, r64.frame.bounds(), v64, Range{.min = 0, .max = 9999}, 2, pos64, blink64);
		r64.input.now_ms = widgets::core::kFlashTime;
		decimal_value(r64.frame, r64.frame.bounds(), v64, Range{.min = 0, .max = 9999}, 2, pos64, blink64);
		expect(r64.lit(33, 20)).to_be_true();
		expect(r64.lit(87, 41)).to_be_true();
		expect(r64.lit(102, 42)).to_be_true();
		r64.reference.draw_string("12", 23, 20, 18, 20, 0, 128, true);
		r64.reference.draw_string(".", 23 + 2 * 18, 20, 9, 20, 0, 128, true);
		r64.reference.draw_string("34", 23 + 2 * 18 + 9, 20, 18, 20, 0, 128, true);
		r64.reference.invert_area(87, 16, 41, 42);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
	});

	it("zero-pads to places + 1 digits and drops the period at places 0", _ {
		uitest::Rig48 r;
		int32_t value = 5;                     // intToString(5, buffer, 3) == "005"
		int8_t edit_pos = 0;
		widgets::core::Blink blink;
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 999}, 2, edit_pos, blink);
		// 18*3 + 9 = 63 wide -> starts at (128 - 63) >> 1 = 32: "0" at 32..49, "." at 50..58.
		r.reference.draw_string("0", 32, 20, 18, 20, 0, 128, true);
		r.reference.draw_string(".", 32 + 18, 20, 9, 20, 0, 128, true);
		r.reference.draw_string("05", 32 + 18 + 9, 20, 18, 20, 0, 128, true);
		expect(r.pbm()).to_equal(r.reference_pbm());

		uitest::Rig48 whole;
		int32_t v = 42;
		int8_t pos = 0;
		widgets::core::Blink b;
		decimal_value(whole.frame, whole.frame.bounds(), v, Range{.min = 0, .max = 99}, 0, pos, b);
		// places 0 skips the whole period branch: 18*2 = 36 wide, at 46.
		whole.reference.draw_string("42", 46, 20, 18, 20, 0, 128, true);
		expect(whole.pbm()).to_equal(whole.reference_pbm());
	});

	it("moves the cursor with the horizontal encoder and lights it at once", _ {
		uitest::Rig48 r;
		int32_t value = 1234;
		int8_t edit_pos = 0;
		widgets::core::Blink blink;
		r.input.now_ms = 5000;
		r.input.horizontal = -1;               // one place left
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);
		expect(int(edit_pos)).to_equal(1);
		// movingCursor -> setupBlink(..., true) inverts immediately: the cursor is one digit
		// (18px) left of where edit_pos 0 put it, i.e. 69..84.
		expect(r.lit(69, 41)).to_be_true();
		expect(r.lit(84, 42)).to_be_true();
		expect(r.lit(85, 41)).to_be_false();
		expect(r.lit(87, 41)).to_be_false();
		expect(*r.gate.next_deadline()).to_equal(uint32_t(5000 + widgets::core::kFlashTime));

		r.input.horizontal = 1;                // back to the right
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);
		expect(int(edit_pos)).to_equal(0);
		expect(r.lit(87, 41)).to_be_true();

		// At the right-hand end a further positive tick does nothing.
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);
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
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);
		expect(r.lit(87, 41)).to_be_false();   // plain redraw: dark for the first kFlashTime

		r.input.horizontal = 1;                // blocked: edit_pos is already 0
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);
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
		small.input.horizontal = -1;
		decimal_value(small.frame, small.frame.bounds(), v, Range{.min = 0, .max = 99}, 2, pos, b);
		expect(int(pos)).to_equal(2);
		// "042" is 3 digits + period = 63px wide, centred at x 32; edit_pos 2 puts the cursor
		// under the leading digit at 32..49, so the band is 33..48.
		expect(small.lit(33, 41)).to_be_true();
		expect(small.lit(48, 42)).to_be_true();
		expect(small.lit(32, 41)).to_be_false();
	});

	it("moves a decimal by 10^edit_pos per select detent", _ {
		// Main's `Decimal::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/decimal.cpp`).
		uitest::Rig48 r;
		int32_t value = 100;
		int8_t edit_pos = 1;
		widgets::core::Blink blink;
		r.input.turn = 2;
		const widgets::core::Response resp = decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);
		expect(value).to_equal(120);           // offset * 10^edit_pos
		expect(resp.changed).to_be_true();

		edit_pos = 3;                           // 10^3 per detent now, so a max int8_t turn clamps
		r.input.turn = 127;                    // way past the top: clamps
		const widgets::core::Response clamped = decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);
		expect(value).to_equal(9999);
		expect(clamped.changed).to_be_true();

		const widgets::core::Response stuck = decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, edit_pos, blink);
		expect(value).to_equal(9999);           // already at the top: nothing left to move
		expect(stuck.changed).to_be_false();

		// The gold knobs never reach a decimal either.
		r.input.turn = 0;
		int32_t ignored = 1234;
		int8_t ignored_pos = 2;
		widgets::core::Blink ignored_blink;
		r.input.edit[0] = 3;
		r.input.edit[1] = 3;
		decimal_value(r.frame, r.frame.bounds(), ignored, Range{.min = 0, .max = 9999}, 2, ignored_pos, ignored_blink);
		expect(ignored).to_equal(1234);

		r.input.edit[0] = 0;
		r.input.edit[1] = 0;
		r.input.turn = 3;
		int32_t unfocused = 1234;
		int8_t pos = 2;
		widgets::core::Blink b;
		decimal_value(r.frame, r.frame.bounds(), unfocused, Range{.min = 0, .max = 9999}, 2, pos, b, false);
		expect(unfocused).to_equal(1234);
	});

	it("draws a drawInteger label where the digits go, in their face, keeping the continuous bar", _ {
		// `arpeggiator::Rhythm::drawInteger` inside `IntegerContinuous::drawPixelsForOled`: the label takes the digits'
		// place and the bar is drawn as for any continuous value. So "7ms" as a label draws exactly as 7 with unit "ms".
		const auto seven_ms = [](int32_t, const void*, std::span<char> out) -> std::string_view {
			constexpr std::string_view kText = "7ms";
			std::copy(kText.begin(), kText.end(), out.begin());
			return {out.data(), kText.size()};
		};
		uitest::Rig48 labelled;
		int32_t a = 7;
		int_value(labelled.frame, labelled.frame.bounds(), a, Range{.min = 0, .max = 50},
		          ValueStyle{.continuous = true, .label = seven_ms, .label_in_digits = true});
		uitest::Rig48 digits;
		int32_t b = 7;
		int_value(digits.frame, digits.frame.bounds(), b, Range{.min = 0, .max = 50},
		          ValueStyle{.unit = "ms", .continuous = true});
		expect(labelled.pbm()).to_equal(digits.pbm());
	});

	it("draws a named decimal as its word with no cursor, and refuses the horizontal encoder there", _ {
		// `cv::Volts::drawPixelsForOled`: drawStringCentred("Hz/V", 20, kTextHugeSpacingX, kTextHugeSizeY), no
		// setupBlink; `horizontalEncoderAction` returns at 0.
		const auto hz_per_volt = [](int32_t v, const void*, std::span<char> out) -> std::string_view {
			if (v != 0) {
				return {};
			}
			constexpr std::string_view kWord = "Hz/V";
			std::copy(kWord.begin(), kWord.end(), out.begin());
			return {out.data(), kWord.size()};
		};
		uitest::Rig48 r;
		int32_t value = 0;
		int8_t edit_pos = 1;
		widgets::core::Blink blink;
		r.input.horizontal = -1;
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 200}, 2, edit_pos, blink, true,
		              ValueStyle{.label = hz_per_volt});
		expect(int(edit_pos)).to_equal(1);
		r.reference.draw_string_centred("Hz/V", 20, 18, 20);
		expect(r.pbm()).to_equal(r.reference_pbm());

		uitest::Rig48 moved;
		int32_t five = 5;
		moved.input.horizontal = -1;
		decimal_value(moved.frame, moved.frame.bounds(), five, Range{.min = 0, .max = 200}, 2, edit_pos, blink, true,
		              ValueStyle{.label = hz_per_volt});
		expect(int(edit_pos)).to_equal(2);     // a value the label does not name has its cursor
	});

	it("does not light the blink for a tick on a named value, even when the same frame's turn unnames it", _ {
		// Main: `Volts::horizontalEncoderAction` does nothing at 0 (no movingCursor); the select turn that follows
		// restarts the blink dark. A tick on a named value is not a cursor move.
		const auto hz_per_volt = [](int32_t v, const void*, std::span<char> out) -> std::string_view {
			if (v != 0) {
				return {};
			}
			constexpr std::string_view kWord = "Hz/V";
			std::copy(kWord.begin(), kWord.end(), out.begin());
			return {out.data(), kWord.size()};
		};
		uitest::Rig48 r;
		int32_t value = 0;
		int8_t edit_pos = 1;
		widgets::core::Blink blink;
		r.input.now_ms = 5000;
		r.input.horizontal = -1;
		r.input.turn = 1;
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = 0, .max = 200}, 2, edit_pos, blink, true,
		              ValueStyle{.label = hz_per_volt});
		expect(value).to_equal(10);
		expect(int(edit_pos)).to_equal(1);
		expect(widgets::core::blink_lit(blink, 5000)).to_be_false();
	});

	it("restarts a turn up from below zero at minus one step, so the first detent lands on 0", _ {
		// `osc::RetriggerPhase::selectEncoderAction`: setValue(-getNumberEditSize()) before Decimal's own add.
		uitest::Rig48 r;
		int32_t value = -1;
		int8_t edit_pos = 1;
		widgets::core::Blink blink;
		r.input.turn = 1;
		decimal_value(r.frame, r.frame.bounds(), value, Range{.min = -1, .max = 360}, 0, edit_pos, blink, true,
		              ValueStyle{.restart_from_negative = true});
		expect(value).to_equal(0);

		uitest::Rig48 plain;
		int32_t without = -1;
		plain.input.turn = 1;
		decimal_value(plain.frame, plain.frame.bounds(), without, Range{.min = -1, .max = 360}, 0, edit_pos, blink);
		expect(without).to_equal(9);           // without it the detent is a plain 10^1

		uitest::Rig48 down;
		int32_t floor = -1;
		down.input.turn = -1;
		decimal_value(down.frame, down.frame.bounds(), floor, Range{.min = -1, .max = 360}, 0, edit_pos, blink, true,
		              ValueStyle{.restart_from_negative = true});
		expect(floor).to_equal(-1);            // a turn down clamps as Decimal's does
	});

	// --------------------------------------------------------------- enum_value

	it("windows six names around the current one", _ {
		const std::string_view names[] = {"AAA", "BBB", "CCC", "DDD", "EEE", "FFF"};
		uitest::Rig48 r;
		int32_t index = 4;
		widgets::core::ListState st;
		widgets::core::ScrollText sc;
		const widgets::core::Response resp = enum_value(r.frame, menu_rect(r.frame), index, names, st, sc);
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
			r.reference.draw_string(names[3 + o], kTextSpacingX, 19 + 9 * o, 6, 9);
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
		enum_value(r64.frame, menu_rect(r64.frame), i64, names, st64, sc64);
		expect(st64.scroll).to_equal(int16_t(1));
		for (int o = 0; o < 5; o++) {
			r64.reference.draw_string(names[1 + o], kTextSpacingX, 15 + 9 * o, 6, 9);
		}
		r64.reference.invert_area_rounded(0, 128, 15 + 27, 15 + 27 + 8, BorderRadius::Small, true);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
	});

	it("scales an enumeration's select turn by 5 while shift is held, then clamps", _ {
		// `SoundEditor::selectEncoderAction`'s scaledOffset reaches `Enumeration::selectEncoderAction` too.
		const std::string_view names[] = {"A", "B", "C", "D", "E", "F", "G", "H"};
		uitest::Rig48 r;
		widgets::core::ListState st;
		widgets::core::ScrollText sc;
		int32_t index = 1;
		r.input.turn = 1;
		r.input.shift = true;
		enum_value(r.frame, menu_rect(r.frame), index, names, st, sc);
		expect(index).to_equal(6);
		enum_value(r.frame, menu_rect(r.frame), index, names, st, sc);
		expect(index).to_equal(7); // clamped at the last option
	});

	it("clamps by default and wraps when asked", _ {
		const std::string_view names[] = {"AAA", "BBB", "CCC", "DDD", "EEE", "FFF"};
		uitest::Rig48 r;
		widgets::core::ListState st;
		widgets::core::ScrollText sc;

		// Enumeration::wrapAround() (`origin/main:src/deluge/gui/menu_item/enumeration.cpp`) is false by default, so
		// the out-of-range turn clamps.
		int32_t index = 5;
		r.input.turn = 1;
		const widgets::core::Response clamped = enum_value(r.frame, menu_rect(r.frame), index, names, st, sc);
		expect(index).to_equal(5);
		expect(clamped.changed).to_be_false();

		// mod(nextValue, numOptions), which is positive-valued.
		const widgets::core::Response wrapped = enum_value(r.frame, menu_rect(r.frame), index, names, st, sc, true);
		expect(index).to_equal(0);
		expect(wrapped.changed).to_be_true();

		r.input.turn = -1;
		enum_value(r.frame, menu_rect(r.frame), index, names, st, sc, true);
		expect(index).to_equal(5);
		enum_value(r.frame, menu_rect(r.frame), index, names, st, sc);   // -1 from 5, no wrapping needed
		expect(index).to_equal(4);

		r.input.turn = 0;
		r.input.select_pressed = true;
		const widgets::core::Response entered = enum_value(r.frame, menu_rect(r.frame), index, names, st, sc);
		expect(entered.entered).to_be_true();
	});

	it("turns five options a click while SHIFT is held, and wraps by the scaled offset", _ {
		const std::string_view names[] = {"AAA", "BBB", "CCC", "DDD", "EEE", "FFF"};
		uitest::Rig48 r;
		widgets::core::ListState st;
		widgets::core::ScrollText sc;
		r.input.shift = true;

		// Five options up from 4 is 9, which wraps to 3; five down from 1 is -4, which wraps to 2.
		int32_t index = 4;
		r.input.turn = 1;
		enum_value(r.frame, menu_rect(r.frame), index, names, st, sc, true);
		expect(index).to_equal(3);
		r.input.turn = -1;
		index = 1;
		enum_value(r.frame, menu_rect(r.frame), index, names, st, sc, true);
		expect(index).to_equal(2);

		// Without wrapping the scaled offset clamps instead.
		index = 4;
		r.input.turn = 1;
		enum_value(r.frame, menu_rect(r.frame), index, names, st, sc);
		expect(index).to_equal(5);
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
		enum_value(r.frame, menu_rect(r.frame), index, names, st, sc);
		expect(st.scroll).to_equal(int16_t(99));
		expect(st.rows_last).to_equal(int16_t(200));
		r.reference.draw_string("XX", kTextSpacingX, 19, 6, 9);
		r.reference.draw_string("HERE", kTextSpacingX, 28, 6, 9);
		r.reference.draw_string("XX", kTextSpacingX, 37, 6, 9);
		r.reference.invert_area_rounded(0, 128, 28, 36, BorderRadius::Small, true);
		expect(r.pbm()).to_equal(r.reference_pbm());

		// Both ends, where Selection's pos/tail rule switches branches: at the head nBefore < pos
		// pulls pos to 0, at the tail nAfter < tail pulls the window flush against the end.
		uitest::Rig48 head;
		int32_t first = 0;
		widgets::core::ListState head_st;
		widgets::core::ScrollText head_sc;
		enum_value(head.frame, menu_rect(head.frame), first, names, head_st, head_sc);
		expect(head_st.scroll).to_equal(int16_t(0));

		uitest::Rig48 tail;
		int32_t last = 199;
		widgets::core::ListState tail_st;
		widgets::core::ScrollText tail_sc;
		enum_value(tail.frame, menu_rect(tail.frame), last, names, tail_st, tail_sc);
		expect(tail_st.scroll).to_equal(int16_t(197));
		tail.reference.draw_string("XX", kTextSpacingX, 19, 6, 9);
		tail.reference.draw_string("XX", kTextSpacingX, 28, 6, 9);
		tail.reference.draw_string("XX", kTextSpacingX, 37, 6, 9);
		tail.reference.invert_area_rounded(0, 128, 37, 45, BorderRadius::Small, true);
		expect(tail.pbm()).to_equal(tail.reference_pbm());
	});

	it("lays out relative to the rect it is given", _ {
		// Every golden above uses the rect that reproduces legacy -- f.bounds() for the two
		// number widgets (legacy centred over the panel and measured its 18 from the panel top)
		// and menu_rect(f) for the two list widgets (legacy's base-y). A different rect moves the
		// widget by exactly that rect's offset, except decimal_value's two y constants, which are
		// canvas-absolute in legacy and stay put.
		uitest::Rig48 r;
		int32_t value = 42;
		int_value(r.frame, Rect{0, 5, 64, 38}, value, Range{.min = 0, .max = 128});
		// Centred over 64px at local y 5 + kValueY = 23, i.e. canvas row 28.
		r.reference.draw_string_centred("42", 5 + 18 + 5, 18, 20, 32);
		expect(r.pbm()).to_equal(r.reference_pbm());

		uitest::Rig48 d;
		int32_t dv = 42;
		int8_t pos = 0;
		widgets::core::Blink blink;
		decimal_value(d.frame, Rect{0, 0, 64, 43}, dv, Range{.min = 0, .max = 99}, 0, pos, blink);
		// x follows the rect -- (64 - 36) >> 1 = 14 -- but y is still the canvas-absolute 20,
		// not rect.y + anything.
		d.reference.draw_string("42", 14, 20, 18, 20, 0, 64, true);
		expect(d.pbm()).to_equal(d.reference_pbm());

		uitest::Rig48 t;
		bool on = true;
		widgets::core::ScrollText sc;
		toggle(t.frame, Rect{0, 20, 128, 18}, on, "OFF", "ON", sc);
		// Rows at local 20 and 29, i.e. canvas 25 and 34.
		t.reference.draw_string("OFF", kTextSpacingX, 25, kTextSpacingX, kTextSpacingY);
		t.reference.draw_string("ON", kTextSpacingX, 34, kTextSpacingX, kTextSpacingY);
		t.reference.invert_area_rounded(0, 128, 34, 42, BorderRadius::Small, true);
		expect(t.pbm()).to_equal(t.reference_pbm());

		const std::string_view names[] = {"AAA", "BBB"};
		uitest::Rig48 e;
		int32_t index = 1;
		widgets::core::ListState st;
		widgets::core::ScrollText esc;
		enum_value(e.frame, Rect{0, 20, 128, 18}, index, names, st, esc);
		e.reference.draw_string("AAA", kTextSpacingX, 25, kTextSpacingX, kTextSpacingY);
		e.reference.draw_string("BBB", kTextSpacingX, 34, kTextSpacingX, kTextSpacingY);
		e.reference.invert_area_rounded(0, 128, 34, 42, BorderRadius::Small, true);
		expect(e.pbm()).to_equal(e.reference_pbm());
	});

	// ------------------------------------------------------------------- toggle

	it("draws the two legacy toggle rows with the current one highlighted", _ {
		uitest::Rig48 r;
		bool value = true;
		widgets::core::ScrollText sc;
		const widgets::core::Response resp = toggle(r.frame, menu_rect(r.frame), value, "OFF", "ON", sc);
		expect(resp.changed).to_be_false();

		// yPixel = 14 + OLED_MAIN_TOPMOST_PIXEL = 19, rows kTextSpacingY apart, drawString at
		// kTextSpacingX, and invertLeftEdgeForMenuHighlighting(0, 128, yPixel, yPixel + 8) on the
		// selected one.
		expect(r.lit(6, 21)).to_be_true();     // the 'O' of the unhighlighted first row
		expect(r.lit(0, 28)).to_be_false();    // rounded corner of the second row's highlight
		expect(r.lit(0, 29)).to_be_true();
		expect(r.lit(127, 36)).to_be_false();  // bottom-right corner
		expect(r.lit(126, 36)).to_be_true();
		r.reference.draw_string("OFF", kTextSpacingX, 19, kTextSpacingX, kTextSpacingY);
		r.reference.draw_string("ON", kTextSpacingX, 28, kTextSpacingX, kTextSpacingY);
		r.reference.invert_area_rounded(0, 128, 28, 36, BorderRadius::Small, true);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/toggle_on_48.pbm", r.pbm());

		uitest::Rig48 off;
		bool off_value = false;
		widgets::core::ScrollText off_sc;
		toggle(off.frame, menu_rect(off.frame), off_value, "OFF", "ON", off_sc);
		off.reference.draw_string("OFF", kTextSpacingX, 19, kTextSpacingX, kTextSpacingY);
		off.reference.draw_string("ON", kTextSpacingX, 28, kTextSpacingX, kTextSpacingY);
		off.reference.invert_area_rounded(0, 128, 19, 27, BorderRadius::Small, true);
		expect(off.pbm()).to_equal(off.reference_pbm());

		// The 64-row panel puts the same two rows at base-y 15.
		uitest::Rig64 r64;
		bool v64 = true;
		widgets::core::ScrollText sc64;
		toggle(r64.frame, menu_rect(r64.frame), v64, "OFF", "ON", sc64);
		r64.reference.draw_string("OFF", kTextSpacingX, 15, kTextSpacingX, kTextSpacingY);
		r64.reference.draw_string("ON", kTextSpacingX, 24, kTextSpacingX, kTextSpacingY);
		r64.reference.invert_area_rounded(0, 128, 24, 32, BorderRadius::Small, true);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
	});

	it("selects by turn direction and leaves the value alone on a select press", _ {
		uitest::Rig48 r;
		bool value = false;
		widgets::core::ScrollText sc;

		// Toggle::selectEncoderAction is setValue(offset > 0), NOT a flip: turning up twice
		// leaves it on.
		r.input.turn = 1;
		expect(toggle(r.frame, menu_rect(r.frame), value, "OFF", "ON", sc).changed).to_be_true();
		expect(value).to_be_true();
		expect(toggle(r.frame, menu_rect(r.frame), value, "OFF", "ON", sc).changed).to_be_false();
		expect(value).to_be_true();

		r.input.turn = -1;
		expect(toggle(r.frame, menu_rect(r.frame), value, "OFF", "ON", sc).changed).to_be_true();
		expect(value).to_be_false();

		// A select press on THIS screen does not touch the value. The two-row screen only exists
		// while the Toggle is the current menu item -- Toggle::shouldEnterSubmenu() is false, so
		// no submenu navigation can enter it -- and on that branch Toggle::selectButtonPress
		// returns nullptr without calling toggleValue(), after which the scene runs
		// goUpOneLevel(). The toggleValue() branch fires only for a Toggle drawn as a row inside a
		// Submenu, where the parent's list row carries the checkbox icon.
		r.input.turn = 0;
		r.input.select_pressed = true;
		const bool before = value;
		const widgets::core::Response pressed = toggle(r.frame, menu_rect(r.frame), value, "OFF", "ON", sc);
		expect(value).to_equal(before);
		expect(pressed.changed).to_be_false();
		expect(pressed.entered).to_be_true();   // the scene navigates, as it does for enum_value
	});

	// ---------------------------------------------------------------- range_value

	// `Range::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/range.cpp`) is a *different* routine
	// from `Integer::drawPixelsForOled`, and the difference is load-bearing: it centres on
	// `kTextHugeSpacingX * character_count` -- a monospaced width -- where Integer centres on
	// `get_string_width_in_pixels`. For "60" the two agree by luck; for the strings below they do
	// not, which is why each example replays legacy's own `draw_string(buffer, stringStartX, ...)`
	// rather than `draw_string_centred`.

	it("draws just the low end when the ends are equal and no edge is selected", _ {
		uitest::Rig48 r;
		int32_t lower = 120, upper = 120;
		RangeEdge edge = RangeEdge::Off;
		const widgets::core::Response resp = range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge,
		                                  fmt_int, RangeClamp::Push);
		expect(resp.focused).to_be_true();
		expect(resp.changed).to_be_false();

		// getText's mayShowJustOne arm (`origin/main:src/deluge/gui/menu_item/integer_range.cpp`): rightLength 0, so
		// textLength is 3, stringWidth 54, stringStartX (128 - 54) >> 1 == 37.
		r.reference.draw_string("120", 37, 18 + 5, kTextHugeSpacingX, kTextHugeSizeY);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_point_48.pbm", r.pbm());

		uitest::Rig64 r64;
		int32_t l64 = 120, u64 = 120;
		RangeEdge e64 = RangeEdge::Off;
		range_value(r64.frame, r64.frame.bounds(), l64, u64, Range{.min = 60, .max = 240}, e64, fmt_int,
		            RangeClamp::Push);
		r64.reference.draw_string("120", 37, 18 + 0, kTextHugeSpacingX, kTextHugeSizeY);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_point_64.pbm", r64.pbm());
	});

	it("draws both ends with a hyphen once they differ, at both geometries", _ {
		uitest::Rig48 r;
		int32_t lower = 90, upper = 150;
		RangeEdge edge = RangeEdge::Off;
		range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge, fmt_int,
		            RangeClamp::Push);
		// leftLength 2 + rightLength 3 + 1 for the '-' == 6; stringWidth 108; startX (128-108)>>1 == 10.
		r.reference.draw_string("90-150", 10, 18 + 5, kTextHugeSpacingX, kTextHugeSizeY);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_split_48.pbm", r.pbm());

		uitest::Rig64 r64;
		int32_t l64 = 90, u64 = 150;
		RangeEdge e64 = RangeEdge::Off;
		range_value(r64.frame, r64.frame.bounds(), l64, u64, Range{.min = 60, .max = 240}, e64, fmt_int,
		            RangeClamp::Push);
		r64.reference.draw_string("90-150", 10, 18 + 0, kTextHugeSpacingX, kTextHugeSizeY);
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
		range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 0, .max = 99}, edge, fmt_int,
		            RangeClamp::Push);
		// "7-7": textLength 3, stringWidth 54, startX 37. Left highlight is 1 digit wide from 37.
		r.reference.draw_string("7-7", 37, 18 + 5, kTextHugeSpacingX, kTextHugeSizeY);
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
		range_value(left.frame, left.frame.bounds(), l, u, Range{.min = 60, .max = 240}, edge, fmt_int,
		            RangeClamp::Push);
		left.reference.draw_string("90-150", 10, 18 + 5, kTextHugeSpacingX, kTextHugeSizeY);
		left.reference.invert_area(10, kTextHugeSpacingX * 2, 18 + 5 - 1, 18 + 5 - 1 + kTextHugeSizeY + 1);
		expect(left.pbm()).to_equal(left.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_left_48.pbm", left.pbm());

		uitest::Rig48 right;
		int32_t l2 = 90, u2 = 150;
		RangeEdge redge = RangeEdge::Right;
		range_value(right.frame, right.frame.bounds(), l2, u2, Range{.min = 60, .max = 240}, redge, fmt_int,
		            RangeClamp::Push);
		right.reference.draw_string("90-150", 10, 18 + 5, kTextHugeSpacingX, kTextHugeSizeY);
		// stringEndX = (128 + 108) >> 1 == 118; the 3-digit right end starts at 118 - 54 == 64.
		right.reference.invert_area(64, kTextHugeSpacingX * 3, 18 + 5 - 1, 18 + 5 - 1 + kTextHugeSizeY + 1);
		expect(right.pbm()).to_equal(right.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_right_48.pbm", right.pbm());

		uitest::Rig64 r64;
		int32_t l64 = 90, u64 = 150;
		RangeEdge e64 = RangeEdge::Right;
		range_value(r64.frame, r64.frame.bounds(), l64, u64, Range{.min = 60, .max = 240}, e64, fmt_int,
		            RangeClamp::Push);
		r64.reference.draw_string("90-150", 10, 18 + 0, kTextHugeSpacingX, kTextHugeSizeY);
		r64.reference.invert_area(64, kTextHugeSpacingX * 3, 18 + 0 - 1, 18 + 0 - 1 + kTextHugeSizeY + 1);
		expect(r64.pbm()).to_equal(r64.reference_pbm());
		expect_golden(self, "ui/widgets/range_value_right_64.pbm", r64.pbm());
	});

	it("walks the edge with the horizontal encoder exactly as Range::horizontalEncoderAction does", _ {
		// `Range::horizontalEncoderAction` (`origin/main:src/deluge/gui/menu_item/range.cpp`) as a table: a turn
		// towards the end already selected switches editing off; any other turn selects the end the turn points at.
		struct Step {
			RangeEdge from;
			int8_t horizontal;
			RangeEdge to;
		};
		const Step steps[] = {
		    {RangeEdge::Off, -1, RangeEdge::Left},
		    {RangeEdge::Off, 1, RangeEdge::Right},
		    {RangeEdge::Left, -1, RangeEdge::Off},
		    {RangeEdge::Left, 1, RangeEdge::Right},
		    {RangeEdge::Right, 1, RangeEdge::Off},
		    {RangeEdge::Right, -1, RangeEdge::Left},
		    {RangeEdge::Left, 0, RangeEdge::Left},    // no turn, no move
		};
		for (const Step& step : steps) {
			uitest::Rig48 r;
			int32_t lower = 90, upper = 150;
			RangeEdge edge = step.from;
			r.input.horizontal = step.horizontal;
			const widgets::core::Response resp = range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240},
			                                  edge, fmt_int, RangeClamp::Push);
			expect(static_cast<int>(edge)).to_equal(static_cast<int>(step.to));
			expect(resp.changed).to_equal(step.from != step.to);
			expect(lower).to_equal(90);   // the horizontal encoder never moves a value
			expect(upper).to_equal(150);
		}
	});

	it("moves the selected range edge on the select turn", _ {
		// Main's `IntegerRange::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/integer_range.cpp`).
		uitest::Rig48 r;
		int32_t lower = 3, upper = 9;
		RangeEdge edge = RangeEdge::Left;
		r.input.turn = 2;
		const widgets::core::Response resp = range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 0, .max = 99}, edge,
		                                  fmt_int, RangeClamp::Push);
		expect(lower).to_equal(5);
		expect(resp.changed).to_be_true();
	});

	it("ignores the gold knobs on a range too", _ {
		uitest::Rig48 r;
		int32_t lower = 90, upper = 150;
		RangeEdge edge = RangeEdge::Left;
		r.input.edit[0] = 5;
		r.input.edit[1] = 5;
		const widgets::core::Response resp = range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge,
		                                  fmt_int, RangeClamp::Push);
		expect(lower).to_equal(90);
		expect(upper).to_equal(150);
		expect(resp.changed).to_be_false();
	});

	it("reads nothing at all when unfocused", _ {
		uitest::Rig48 r;
		int32_t lower = 90, upper = 150;
		RangeEdge edge = RangeEdge::Left;
		r.input.horizontal = 1;
		r.input.turn = 3;
		const widgets::core::Response resp = range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge,
		                                  fmt_int, RangeClamp::Push, /*focused=*/false);
		expect(resp.focused).to_be_false();
		expect(static_cast<int>(edge)).to_equal(static_cast<int>(RangeEdge::Left));
		expect(lower).to_equal(90);
		expect(upper).to_equal(150);
		// ... and it still draws, which is what an unfocused render is for.
		r.reference.draw_string("90-150", 10, 18 + 5, kTextHugeSpacingX, kTextHugeSizeY);
		r.reference.invert_area(10, kTextHugeSpacingX * 2, 18 + 5 - 1, 18 + 5 - 1 + kTextHugeSizeY + 1);
		expect(r.pbm()).to_equal(r.reference_pbm());
	});

	it("pushes the far end with RangeClamp::Push, the IntegerRange rule", _ {
		// `IntegerRange::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/integer_range.cpp`): each end
		// moves inside [min, max] and drags the other along rather than crossing it.
		{
			uitest::Rig48 r;
			int32_t lower = 100, upper = 100;
			RangeEdge edge = RangeEdge::Left;
			r.input.turn = 5;
			expect(range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge, fmt_int,
			                   RangeClamp::Push)
			           .changed)
			    .to_be_true();
			expect(lower).to_equal(105);
			expect(upper).to_equal(105);   // dragged
		}
		{
			uitest::Rig48 r;
			int32_t lower = 100, upper = 100;
			RangeEdge edge = RangeEdge::Right;
			r.input.turn = -5;
			range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge, fmt_int,
			            RangeClamp::Push);
			expect(upper).to_equal(95);
			expect(lower).to_equal(95);    // dragged the other way
		}
		{
			uitest::Rig48 r;   // and it still clamps at the outer bounds
			int32_t lower = 60, upper = 240;
			RangeEdge edge = RangeEdge::Left;
			r.input.turn = -1;
			expect(range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge, fmt_int,
			                   RangeClamp::Push)
			           .changed)
			    .to_be_false();
			expect(lower).to_equal(60);
		}
	});

	it("bounds each end against the other with RangeClamp::Bound, the KeyRange rule", _ {
		// `KeyRange::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/key_range.cpp`): the other end IS the
		// bound, so an end stops dead at its neighbour and the neighbour never moves. This is the example that
		// separates the two policies: with Push the same detent would give 6-6.
		{
			uitest::Rig48 r;
			int32_t lower = 5, upper = 5;
			RangeEdge edge = RangeEdge::Left;
			r.input.turn = 1;
			expect(range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 0, .max = 11}, edge, fmt_int,
			                   RangeClamp::Bound)
			           .changed)
			    .to_be_false();
			expect(lower).to_equal(5);
			expect(upper).to_equal(5);
		}
		{
			uitest::Rig48 r;
			int32_t lower = 2, upper = 9;
			RangeEdge edge = RangeEdge::Left;
			r.input.turn = 100;   // way past the upper end
			range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 0, .max = 11}, edge, fmt_int,
			            RangeClamp::Bound);
			expect(lower).to_equal(9);
			expect(upper).to_equal(9);   // untouched: it was already there
		}
		{
			uitest::Rig48 r;
			int32_t lower = 2, upper = 9;
			RangeEdge edge = RangeEdge::Right;
			r.input.turn = -100;
			range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 0, .max = 11}, edge, fmt_int,
			            RangeClamp::Bound);
			expect(upper).to_equal(2);
			expect(lower).to_equal(2);
		}
	});

	it("with no edge selected, moves a coincident pair as one and refuses to move a split one", _ {
		// The one statement both subclasses share (`IntegerRange::selectEncoderAction` in
		// `origin/main:src/deluge/gui/menu_item/integer_range.cpp`, `KeyRange::selectEncoderAction` in
		// `origin/main:src/deluge/gui/menu_item/key_range.cpp`), and the reason it matters: a range the user has not
		// opened an edge on behaves exactly like a plain number until it is split.
		{
			uitest::Rig48 r;
			int32_t lower = 100, upper = 100;
			RangeEdge edge = RangeEdge::Off;
			r.input.turn = 3;   // one select detent, one unit per detent at the default step
			expect(range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge, fmt_int,
			                   RangeClamp::Push)
			           .changed)
			    .to_be_true();
			expect(lower).to_equal(103);
			expect(upper).to_equal(103);
		}
		{
			uitest::Rig48 r;
			int32_t lower = 90, upper = 150;
			RangeEdge edge = RangeEdge::Off;
			r.input.turn = 5;
			expect(range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge, fmt_int,
			                   RangeClamp::Push)
			           .changed)
			    .to_be_false();
			expect(lower).to_equal(90);
			expect(upper).to_equal(150);
		}
	});

	it("moves nothing across twenty quiet ticks", _ {
		// Nothing here is clock-driven -- there is no scroller and no blink -- so the panel must be
		// byte-identical after twenty input-free ticks, and no repaint may be requested.
		uitest::Rig48 r;
		int32_t lower = 90, upper = 150;
		RangeEdge edge = RangeEdge::Right;
		range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge, fmt_int,
		            RangeClamp::Push);
		const std::string first = r.pbm();
		for (uint32_t t = 1; t <= 20; t++) {
			r.begin_tick(t * 15);
			const widgets::core::Response resp = range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 60, .max = 240},
			                                  edge, fmt_int, RangeClamp::Push);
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
		range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 0, .max = 11}, edge, fmt_note,
		            RangeClamp::Bound);
		// "C#-E": textLength 4, stringWidth 72, startX (128 - 72) >> 1 == 28.
		r.reference.draw_string("C#-E", 28, 18 + 5, kTextHugeSpacingX, kTextHugeSizeY);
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
		range_value(r.frame, r.frame.bounds(), lower, upper, Range{.min = 0, .max = 11}, edge, fmt_note,
		            RangeClamp::Bound, /*focused=*/true, &sharps);
		// "Db-E": textLength 4, as the sharps' "C#-E" is.
		r.reference.draw_string("Db-E", 28, 18 + 5, kTextHugeSpacingX, kTextHugeSizeY);
		expect(r.pbm()).to_equal(r.reference_pbm());
	});
	// ------------------------------------------------------------ the draw-only widgets

	it("draws a value without its turn: show_int leaves the turn unclaimed and reports the press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 turned;
		widgets::core::ScrollText sc;
		turned.input.turn = 3;
		turned.input.select_pressed = true;
		show_int(quiet.frame, quiet.frame.bounds(), 42, Range{.min = 0, .max = 99}, IntLook{.unit = "ms"}, sc);
		const widgets::core::Response r =
		    show_int(turned.frame, turned.frame.bounds(), 42, Range{.min = 0, .max = 99}, IntLook{.unit = "ms"}, sc);
		expect(r.entered).to_be_true();
		expect(turned.ctx.claims.turn).to_be_false();
		expect(turned.pbm()).to_equal(quiet.pbm());

		uitest::Rig48 editor;
		int32_t value = 42;
		int_value(editor.frame, editor.frame.bounds(), value, Range{.min = 0, .max = 99}, ValueStyle{.unit = "ms"});
		expect(quiet.pbm()).to_equal(editor.pbm());
	});

	it("draws an item's own lines in place of the digits", _ {
		uitest::Rig48 r;
		widgets::core::ScrollText sc;
		const IntLines lines{.rows = {"ROW ONE", "ROW TWO", "CHANNEL"}, .number = "3"};
		show_int(r.frame, r.frame.bounds(), 2, Range{.min = 0, .max = 255}, IntLook{.lines = &lines}, sc);
		uitest::Rig48 alone;
		widgets::core::ScrollText sc2;
		int_lines(alone.frame, lines, sc2);
		expect(r.pbm()).to_equal(alone.pbm());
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

		uitest::Rig64 editor;
		int32_t value = 1234;
		int8_t pos = 1;
		widgets::core::Blink b3;
		decimal_value(editor.frame, editor.frame.bounds(), value, Range{.min = 0, .max = 9999}, 2, pos, b3);
		expect(quiet.pbm()).to_equal(editor.pbm());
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

		uitest::Rig48 editor;
		int32_t index = 4;
		widgets::core::ListState st3;
		widgets::core::ScrollText sc3;
		enum_value(editor.frame, menu_rect(editor.frame), index, names, st3, sc3);
		expect(quiet.pbm()).to_equal(editor.pbm());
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

		uitest::Rig64 editor;
		bool value = true;
		widgets::core::ScrollText sc3;
		toggle(editor.frame, menu_rect(editor.frame), value, "OFF", "ON", sc3);
		expect(quiet.pbm()).to_equal(editor.pbm());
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

		uitest::Rig48 editor;
		int32_t lower = 90, upper = 150;
		RangeEdge edge = RangeEdge::Right;
		range_value(editor.frame, editor.frame.bounds(), lower, upper, Range{.min = 60, .max = 240}, edge, fmt_int,
		            RangeClamp::Push);
		expect(quiet.pbm()).to_equal(editor.pbm());
	});
});
DELUGE_SPEC(values_spec, values_w)
