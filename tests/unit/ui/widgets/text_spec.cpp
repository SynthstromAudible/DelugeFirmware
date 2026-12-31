#include "support/frames.h"
#include "support/printers/geometry_printer.h"

#include <cstdint>

#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

#include "cppspec.hpp"

import deluge.ui.gfx.oled.font;
import deluge.ui.gfx.oled.geometry;
import deluge.ui.widgets.core.metrics;
import deluge.ui.widgets.core.style;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.text;

using namespace deluge::ui;
using namespace deluge::ui::widgets::oled;
using deluge::ui::gfx::oled::FontId;
using deluge::ui::gfx::oled::Rect;
namespace uitest = deluge::ui::test;

// Each scene below pins two things. First the individual pixel coordinates the legacy routine
// puts ink on -- read off the legacy renderer, not off this port, so a port that merely agrees
// with itself fails. Second, byte-for-byte equality with the legacy routine drawn into a second
// canvas of the same geometry: the assertions name the coordinates that matter, the comparison
// catches everything else.
//
// Every reference render below spells the legacy textWidth/textHeight as a *literal* (6 and 9
// for the Apple font, 11 and 13 for MetricBold13, ...), never as a font's nominal_advance/line_height.
// Feeding those into both sides of the comparison would let a wrong font metric pass unnoticed;
// the literals are what make the metrics testable.

// clang-format off
describe text_widgets("ui::widgets::oled text & title", $ {
	it("gives each FontId its legacy textHeight and textWidth", _ {
		// FontId::Apple7Padded is the legacy *height 9* shape (kTextSpacingY), not height 7: it
		// carries y_adjust = 1 and so draws the same glyphs one row lower than FontId::Apple7.
		// Height 9 is 126 of the 155 legacy Apple call sites.
		expect(deluge::ui::gfx::oled::font(FontId::Apple7Padded).line_height).to_equal(9);
		expect(deluge::ui::gfx::oled::font(FontId::Apple7Padded).nominal_advance).to_equal(6);
		// MetricBold13's advance is kTextBigSpacingX = 11, NOT the title font's 9.
		// The shrink path fits by the nominal advance, so the wrong value flips the shrink
		// decision itself.
		expect(deluge::ui::gfx::oled::font(FontId::MetricBold13).nominal_advance).to_equal(11);
		expect(deluge::ui::gfx::oled::font(FontId::MetricBold13).line_height).to_equal(13);
		expect(deluge::ui::gfx::oled::font(FontId::MetricBold9).nominal_advance).to_equal(9);
		expect(deluge::ui::gfx::oled::font(FontId::MetricBold9).line_height).to_equal(10);
		expect(deluge::ui::gfx::oled::font(FontId::MetricBold20).nominal_advance).to_equal(18);
		expect(deluge::ui::gfx::oled::font(FontId::MetricBold20).line_height).to_equal(20);
		expect(deluge::ui::gfx::oled::font(FontId::Px5).nominal_advance).to_equal(4);      // kTextSmallSpacingX
		expect(deluge::ui::gfx::oled::font(FontId::Px5).line_height).to_equal(5);
	});
	it("measures by the legacy advance metrics", _ {
		// The Apple face is monospaced at kTextSpacingX for every height in 7..9, so changing the
		// height leaves the width untouched.
		expect(measure("C", FontId::Apple7Padded).w).to_equal(6);
		expect(measure("C", FontId::Apple7Padded).h).to_equal(9);
		expect(measure("SOUND", FontId::MetricBold9).w).to_equal(44);
		// MetricBold9 is *selected* by height 10 (kTextTitleSizeY) though it draws 9 rows;
		// 10 is the number the legacy layout code spaces by, so it is what measure reports.
		expect(measure("SOUND", FontId::MetricBold9).h).to_equal(10);
		expect(measure("SOUND", FontId::MetricBold13).w).to_equal(66);
		expect(measure("SOUND", FontId::MetricBold20).w).to_equal(95);
	});
	it("draws a title at the legacy position with its separator", _ {
		uitest::Rig48 r;
		title(r.frame, "SOUND");
		// legacy Canvas::draw_screen_title: start_y = 1 + visible_top, separator_y = 12 +
		// visible_top, separator spanning 0..width-1. visible_top is 5 here, so rows 6 and 17.
		expect(r.lit(2, 6)).to_be_true();            // top row of the 'S'
		expect(r.lit(1, 8)).to_be_true();            // its left stem
		expect(r.lit(2, 5)).to_be_false();           // nothing on the bezel row above it
		expect(r.lit(0, 17)).to_be_true();           // separator, full width
		expect(r.lit(127, 17)).to_be_true();
		expect(r.lit(0, 16)).to_be_false();
		expect(r.lit(0, 18)).to_be_false();

		r.reference.draw_screen_title("SOUND");
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/title_48.pbm", r.pbm());
	});
	it("draws the title in style.title_font rather than a fixed face", _ {
		// title() draws in style.title_font rather than a fixed face. Both shipped profiles set
		// MetricBold9, so the example above cannot tell a styled title from a hardcoded one --
		// this one gives the style something to prove.
		uitest::Rig48 r;
		widgets::core::Style big = widgets::core::kDelugeStyle48;
		big.title_font = FontId::MetricBold13;
		OledFrame f = root_frame(r.canvas, big, r.ctx);
		title(f, "SOUND");
		// Legacy equivalent: draw_string("SOUND", 0, 1 + 5, FontId::MetricBold13).
		// The 13px face inks rows 6..18; the 9px face stops at 14, so row 16 is the tell.
		expect(r.lit(1, 16)).to_be_true();
		expect(r.lit(1, 9)).to_be_true();
		expect(r.lit(0, 17)).to_be_true();           // separator still at kTitleSeparatorY + 5

		r.reference.draw_string("SOUND", 0, 6, FontId::MetricBold13);
		r.reference.draw_horizontal_line(17, 0, 127);
		expect(r.pbm()).to_equal(r.reference_pbm());
	});
	it("aligns text left, centre and right within a rect", _ {
		uitest::Rig48 r;
		text(r.frame, Rect{0, 0, 128, 9}, "L", {FontId::Apple7Padded, Align::Left});
		text(r.frame, Rect{0, 10, 128, 9}, "C", {FontId::Apple7Padded, Align::Centre});
		text(r.frame, Rect{0, 20, 128, 9}, "R", {FontId::Apple7Padded, Align::Right});
		expect(measure("C", FontId::Apple7Padded).w).to_equal(6);

		// Left: drawString at the rect's left edge, so the 'L' stem is column 0. The rect's
		// y = 0 is canvas row 5, but FontId::Apple7Padded's y_adjust = 1 puts the first inked row at 6 --
		// row 5 stays dark, which is exactly what distinguishes FontId::Apple7Padded from
		// FontId::Apple7.
		expect(r.lit(0, 6)).to_be_true();
		expect(r.lit(0, 5)).to_be_false();
		expect(r.lit(4, 12)).to_be_true();           // the foot of the L ends at column 4
		expect(r.lit(5, 12)).to_be_false();
		// Centre: legacy drawStringCentred puts x at 128/2 - (6 >> 1) = 61.
		expect(r.lit(61, 18)).to_be_true();
		expect(r.lit(60, 18)).to_be_false();
		// Right: legacy drawStringAlignRight puts x at 128 - 6 = 122.
		expect(r.lit(122, 26)).to_be_true();
		expect(r.lit(126, 27)).to_be_true();
		expect(r.lit(121, 26)).to_be_false();

		r.reference.draw_string("L", 0, 5, FontId::Apple7Padded);
		r.reference.draw_string("C", 61, 15, FontId::Apple7Padded);
		r.reference.draw_string("R", 122, 25, FontId::Apple7Padded);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/text_align_48.pbm", r.pbm());
	});
	it("centres an odd-width string the way drawStringCentred rounds it", _ {
		// "SYNTH" in MetricBold9 is 45px, an odd width -- the case where `centre - (w >> 1)`
		// (x = 42) and `(rect.w - w) / 2` (x = 41) disagree. The 'S' glyph's own first column
		// is blank, so the leftmost ink lands at 43, not 42.
		uitest::Rig48 r;
		text(r.frame, Rect{0, 30, 128, 10}, "SYNTH", {FontId::MetricBold9, Align::Centre});
		expect(r.lit(43, 37)).to_be_true();
		expect(r.lit(42, 37)).to_be_false();

		r.reference.draw_string_centred("SYNTH", 35, FontId::MetricBold9);
		expect(r.pbm()).to_equal(r.reference_pbm());
	});
	it("shrinks a long centred string like drawStringCentredShrinkIfNecessary", _ {
		uitest::Rig48 r;
		text(r.frame, Rect{0, 20, 128, 20}, "THIS TITLE IS FAR TOO LONG TO FIT",
		     {FontId::MetricBold20, Align::Centre, true});
		// 33 chars over 128px gives maxTextWidth 3, so newHeight = (20*3)/18 = 3 -> the 5px
		// font, textWidth 3, pixelY += (20-5) >> 1 = 7, and pixelX = (128 - 3*33) >> 1 = 14.
		// Canvas rows 32..36 (local 27 plus visible_top 5), leftmost ink at column 14.
		expect(r.lit(14, 32)).to_be_true();
		expect(r.lit(13, 32)).to_be_false();
		expect(r.lit(14, 31)).to_be_false();         // nothing above the shrunken band
		expect(r.lit(14, 37)).to_be_false();         // nor below it

		r.reference.draw_string_centred_shrink_if_necessary("THIS TITLE IS FAR TOO LONG TO FIT", 25, FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/text_shrink_48.pbm", r.pbm());
	});
	it("uses the 13px font's own 11px advance when deciding to shrink", _ {
		// Isolates a shrink-decision regression: "1234567890123" is 13 chars, so maxTextWidth =
		// 128/13 = 9. With the correct textWidth 11 that trips the shrink test; with the title
		// font's 9 it does not (9 > 9 is false) and the string renders full size. newHeight =
		// (13*9)/11 = 10 -> the 10 rung, textWidth 9, pixelY += (13-10) >> 1 = 1,
		// pixelX = (128 - 9*13) >> 1 = 5.
		uitest::Rig48 r;
		text(r.frame, Rect{0, 10, 128, 13}, "1234567890123", {FontId::MetricBold13, Align::Centre, true});
		expect(r.lit(7, 17)).to_be_true();           // inside the shrunken 9-row band (16..24)
		expect(r.lit(9, 15)).to_be_false();          // the unshrunken render inks row 15 here
		expect(r.lit(9, 25)).to_be_false();          // ...and row 25

		r.reference.draw_string_centred_shrink_if_necessary("1234567890123", 15, FontId::MetricBold13);
		expect(r.pbm()).to_equal(r.reference_pbm());
	});
	it("truncates to fit like drawStringCentered(startX ... totalWidth)", _ {
		uitest::Rig48 r;
		// Trim from the end while the width is >= total_width - 3: the Apple face is 6px per
		// character at height 9, and a 60px slot holds 9 of them (54 < 57 <= 60). Padding is
		// (60 - 54) / 2 = 3 exactly, so x = 10 + 3.
		text(r.frame, Rect{10, 20, 60, 9}, "PORTAMENTO ON THE SLOT", {FontId::Apple7Padded, Align::Centre, false, true});
		expect(r.lit(13, 26)).to_be_true();
		expect(r.lit(12, 26)).to_be_false();
		expect(r.lit(70, 26)).to_be_false();         // nothing past the slot: it really trimmed

		// The 24-character cap is the other half. 30 characters of the 5px font
		// would fit a 128px rect without trimming, so only the cap can shorten this one:
		// 24 chars ink from x = 17, all 30 would start near x = 4.
		text(r.frame, Rect{0, 5, 128, 5}, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123", {FontId::Px5, Align::Centre, false, true});
		expect(r.lit(17, 11)).to_be_true();
		expect(r.lit(8, 11)).to_be_false();

		r.reference.draw_string_fitted("PORTAMENTO ON THE SLOT", 10, 25, FontId::Apple7Padded, 60);
		r.reference.draw_string_fitted("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123", 0, 10, FontId::Px5, 128);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/text_truncate_48.pbm", r.pbm());
	});
	it("renders the same widgets on a 128x64 panel", _ {
		uitest::Rig64 r;
		title(r.frame, "SOUND");
		text(r.frame, Rect{0, 20, 128, 9}, "C", {FontId::Apple7Padded, Align::Centre});
		// visible_top is 0 here, so the same two constants land on rows 1 and 12 rather than
		// 6 and 17 -- the whole point of taking the bezel out of the widget.
		expect(r.lit(2, 1)).to_be_true();
		expect(r.lit(0, 12)).to_be_true();           // separator at 12 + 0
		expect(r.lit(127, 12)).to_be_true();
		expect(r.lit(0, 11)).to_be_false();
		expect(r.lit(61, 23)).to_be_true();          // the centred 'C', x = 61, y = 20 + y_adjust
		expect(r.lit(60, 23)).to_be_false();
		expect(r.lit(61, 20)).to_be_false();         // y_adjust again: the rect's own top row is clear
		expect(r.frame.bounds()).to_equal(Rect{0, 0, 128, 64});

		r.reference.draw_screen_title("SOUND");
		r.reference.draw_string("C", 61, 20, FontId::Apple7Padded);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/title_text_64.pbm", r.pbm());
	});
	it("aligns and shrinks on a 128x64 panel too", _ {
		uitest::Rig64 r;
		text(r.frame, Rect{0, 4, 128, 9}, "L", {FontId::Apple7Padded, Align::Left});
		text(r.frame, Rect{0, 16, 128, 9}, "R", {FontId::Apple7Padded, Align::Right});
		text(r.frame, Rect{0, 30, 128, 20}, "THIS TITLE IS FAR TOO LONG TO FIT",
		     {FontId::MetricBold20, Align::Centre, true});
		expect(r.lit(0, 5)).to_be_true();            // y_adjust: rect y 4 inks from 5
		expect(r.lit(0, 4)).to_be_false();
		expect(r.lit(122, 17)).to_be_true();
		expect(r.lit(121, 17)).to_be_false();
		expect(r.lit(14, 37)).to_be_true();          // shrink: 30 + ((20-5) >> 1) = 37, x = 14
		expect(r.lit(13, 37)).to_be_false();

		r.reference.draw_string("L", 0, 4, FontId::Apple7Padded);
		r.reference.draw_string("R", 122, 16, FontId::Apple7Padded);
		r.reference.draw_string_centred_shrink_if_necessary("THIS TITLE IS FAR TOO LONG TO FIT", 30, FontId::MetricBold20);
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/text_align_shrink_64.pbm", r.pbm());
	});
	it("draws a title without its separator when asked", _ {
		uitest::Rig48 r;
		title(r.frame, "SOUND", false);
		expect(r.lit(2, 6)).to_be_true();
		expect(r.lit(0, 17)).to_be_false();
		r.reference.draw_screen_title("SOUND", false);
		expect(r.pbm()).to_equal(r.reference_pbm());
	});
});
describe title_note_w("ui::widgets::oled::title_note", $ {
	it("draws exactly title() for an empty note", _ {
		uitest::Rig48 r;
		uitest::Rig48 plain;
		title_note(r.frame, "QUANTIZE", "");
		title(plain.frame, "QUANTIZE");
		expect(r.pbm()).to_equal(plain.pbm());
	});

	it("right-aligns the note on the title band, in the rows' face", _ {
		uitest::Rig48 r;
		uitest::Rig48 note_only;
		title_note(r.frame, "Q", "60%");
		note_only.frame.glyphs("60%", 128 - 3 * deluge::ui::widgets::core::kTextSpacingX, 1, FontId::Apple7Padded);
		int32_t lit = 0;
		for (int32_t y = 0; y < r.style.title_height; y++) {
			for (int32_t x = 128 - 18; x < 128; x++) {
				expect(r.lit(x, y + 5)).to_equal(note_only.lit(x, y + 5));
				lit += r.lit(x, y + 5) ? 1 : 0;
			}
		}
		expect(lit).to_be_greater_than(0);
	});

	it("clips a long title short of the note", _ {
		uitest::Rig48 r;
		title_note(r.frame, "A VERY LONG TITLE INDEED", "3/8");
		const int32_t note_x = 128 - 3 * deluge::ui::widgets::core::kTextSpacingX;
		for (int32_t y = 0; y < r.style.title_height; y++) {
			for (int32_t x = note_x - 4; x < note_x; x++) {
				expect(r.lit(x, y + 5)).to_be_false();
			}
		}
		expect(r.lit(0, r.style.title_height + 5)).to_be_true(); // the rule still runs the full width
		expect(r.lit(127, r.style.title_height + 5)).to_be_true();
	});

	it("matches its goldens", _ {
		uitest::Rig48 r48;
		title_note(r48.frame, "QUANTIZE", "60%");
		expect_golden(self, "ui/widgets/title_note_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		title_note(r64.frame, "QUANTIZE", "60%");
		expect_golden(self, "ui/widgets/title_note_64.pbm", r64.pbm());
	});
});

describe row_text_w("ui::widgets::oled row_text", $ {
	// A row of a column is the same draw as the rect written out by hand: the first line's y, the pitch times the row,
	// the frame's width and the font's height.
	it("draws a row as the text in its rect, the pitch times the row below the first", _ {
		uitest::Rig48 by_row;
		row_text(by_row.frame, 3, 2, 12, "HELLO", TextStyle{.font = FontId::Apple7Padded, .align = Align::Centre});
		uitest::Rig48 by_rect;
		text(by_rect.frame, Rect{0, 27, by_rect.frame.bounds().w, 9}, "HELLO",
		     TextStyle{.font = FontId::Apple7Padded, .align = Align::Centre});
		expect(by_row.pbm()).to_equal(by_rect.pbm());
	});
});
DELUGE_SPEC(text_spec, text_widgets, title_note_w, row_text_w)
