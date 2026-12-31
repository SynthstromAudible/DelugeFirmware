#include "support/frames.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.oled.font;
import deluge.ui.gfx.oled.geometry;
import deluge.ui.widgets.core.metrics;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.oled.scroll_text;

using namespace deluge::ui;
using namespace deluge::ui::widgets::oled;
using deluge::ui::gfx::oled::FontId;
using deluge::ui::gfx::oled::Rect;
namespace uitest = deluge::ui::test;

// clang-format off
describe scroll_text_w("ui::widgets::oled::scroll_text", $ {
	it("does not move when the text fits", _ {
		uitest::Rig48 r; widgets::core::ScrollText st;
		scroll_text(r.frame, Rect{6, 14, 122, 9}, "SHORT", FontId::Apple7Padded, st);
		expect(st.offset).to_equal(int16_t(0));
		expect(st.dir).to_equal(int8_t(1));
		expect(r.gate.next_deadline().has_value()).to_be_false();
	});
	it("resets a stale mid-scroll offset/direction when the text now fits", _ {
		uitest::Rig48 r; widgets::core::ScrollText st; st.offset = 20; st.dir = -1;
		scroll_text(r.frame, Rect{6, 14, 122, 9}, "SHORT", FontId::Apple7Padded, st);
		expect(st.offset).to_equal(int16_t(0));
		expect(st.dir).to_equal(int8_t(1));
		expect(r.gate.next_deadline().has_value()).to_be_false();
	});
	it("arms the legacy kScrollTime pause before the first pixel step, then steps one pixel per interval and ping-pongs", _ {
		uitest::Rig48 r; widgets::core::ScrollText st;
		const char* s = "A VERY LONG LABEL THAT DOES NOT FIT ON THE PANEL";
		r.input.now_ms = 0;            scroll_text(r.frame, Rect{6, 14, 122, 9}, s, FontId::Apple7Padded, st);   // arms the initial pause, matching legacy timing
		expect(*r.gate.next_deadline()).to_equal(uint32_t(widgets::core::kScrollTime));
		expect(st.offset).to_equal(int16_t(0));                   // still sitting still during the pause
		r.input.now_ms = widgets::core::kScrollTime;  scroll_text(r.frame, Rect{6, 14, 122, 9}, s, FontId::Apple7Padded, st);   // pause elapsed: first pixel step
		expect(st.offset).to_equal(int16_t(1));
		for (int t = widgets::core::kScrollTime + widgets::core::kScrollStepForwardMs; st.dir > 0; t += widgets::core::kScrollStepForwardMs) {
			r.input.now_ms = t; scroll_text(r.frame, Rect{6, 14, 122, 9}, s, FontId::Apple7Padded, st);
		}
		expect(st.dir).to_equal(int8_t(-1));                       // reached the end and paused
		expect(st.next_step_ms - r.input.now_ms).to_equal(uint32_t(widgets::core::kScrollTime));
	});
	it("is where the time puts it, however often it is drawn: a late render runs the steps it missed", _ {
		const char* s = "A VERY LONG LABEL THAT DOES NOT FIT ON THE PANEL";
		const Rect rect{6, 14, 122, 9};
		const uint32_t end = widgets::core::kScrollTime + 40 * widgets::core::kScrollStepForwardMs + 3;
		uitest::Rig48 every; widgets::core::ScrollText each;
		for (uint32_t t = 0; t <= end; t++) {
			every.input.now_ms = t; scroll_text(every.frame, rect, s, FontId::Apple7Padded, each);
		}
		uitest::Rig48 seldom; widgets::core::ScrollText some;
		for (uint32_t t = 0; t <= end; t += 37) {
			seldom.input.now_ms = t; scroll_text(seldom.frame, rect, s, FontId::Apple7Padded, some);
		}
		seldom.input.now_ms = end; scroll_text(seldom.frame, rect, s, FontId::Apple7Padded, some);
		expect(each.offset).to_equal(int16_t(41));
		expect(some.offset).to_equal(each.offset);
		expect(some.next_step_ms).to_equal(each.next_step_ms);
	});
	it("re-arms the initial pause when the text or rect changes underneath it", _ {
		uitest::Rig48 r; widgets::core::ScrollText st;
		const char* s1 = "A VERY LONG LABEL THAT DOES NOT FIT ON THE PANEL";
		r.input.now_ms = 0;             scroll_text(r.frame, Rect{6, 14, 122, 9}, s1, FontId::Apple7Padded, st);
		r.input.now_ms = widgets::core::kScrollTime;   scroll_text(r.frame, Rect{6, 14, 122, 9}, s1, FontId::Apple7Padded, st);
		expect(st.offset).to_equal(int16_t(1));                    // genuinely mid-scroll now

		// A different label, one character shorter (Apple7Padded is monospaced, so its pixel width
		// differs) -- called well past any due step, so only the content change can be why it
		// re-arms rather than keeps stepping.
		const char* s2 = "A DIFFERENT VERY LONG LABEL THAT ALSO OVERFLOWS";
		r.input.now_ms = widgets::core::kScrollTime + 1000;
		scroll_text(r.frame, Rect{6, 14, 122, 9}, s2, FontId::Apple7Padded, st);
		expect(st.offset).to_equal(int16_t(0));
		expect(st.dir).to_equal(int8_t(1));
		// Checked against state.next_step_ms directly, not r.gate.next_deadline(): the gate
		// keeps the *earliest* pending deadline until it's consumed by needs_frame() (never
		// called in this spec), so the very first call's 400ms request from above is still the
		// one it reports -- next_step_ms is the widget's own rearm, unaffected by that.
		expect(st.next_step_ms - r.input.now_ms).to_equal(uint32_t(widgets::core::kScrollTime));
	});
	it("resets to the start when motion is not allowed", _ {
		uitest::Rig48 r; widgets::core::ScrollText st; st.offset = 20; st.dir = -1;
		scroll_text(r.frame, Rect{6, 14, 122, 9}, "A VERY LONG LABEL THAT DOES NOT FIT ON THE PANEL", FontId::Apple7Padded, st, false);
		expect(st.offset).to_equal(int16_t(0));
		expect(st.dir).to_equal(int8_t(1));
		expect_golden(self, "ui/widgets/scroll_text_start_48.pbm", r.pbm());
	});
	it("clips a scrolled string against a right edge interior to the canvas", _ {
		uitest::Rig48 r; widgets::core::ScrollText st;
		const char* s = "A VERY LONG LABEL THAT DOES NOT FIT ON THE PANEL";
		Rect rect{6, 14, 100, 9}; // right() = 106, strictly inside the 128px canvas
		// Mirrors every scroll_text call onto a second canvas via the same raw Canvas calls
		// scroll_text itself makes (clear_area_exact + draw_string), so the reference accumulates
		// the same call history as the widget rather than being one isolated draw at the end.
		auto mirror = [&] {
			r.reference.clear_area_exact(rect.x, rect.y + 5, rect.right() - 1, rect.bottom() - 1 + 5);
			r.reference.draw_string(s, rect.x, rect.y + 5, FontId::Apple7Padded, st.offset, rect.right());
		};
		r.input.now_ms = 0;            scroll_text(r.frame, rect, s, FontId::Apple7Padded, st); mirror();
		r.input.now_ms = widgets::core::kScrollTime;  scroll_text(r.frame, rect, s, FontId::Apple7Padded, st); mirror(); // offset -> 1
		for (int i = 0; i < 9; i++) {
			r.input.now_ms += widgets::core::kScrollStepForwardMs;
			scroll_text(r.frame, rect, s, FontId::Apple7Padded, st);
			mirror();
		}
		expect(st.offset).to_equal(int16_t(10));
		// Unclipped, the still-scrolling label would keep inking columns well past rect.right()
		// (the string is far longer than the 100px box); confirm nothing lands from rect.right() on.
		for (int y = 19; y <= 27; y++) {
			for (int x = rect.right(); x < 128; x++) {
				expect(r.lit(x, y)).to_be_false();
			}
		}
		expect(r.pbm()).to_equal(r.reference_pbm());
		expect_golden(self, "ui/widgets/scroll_text_mid_48.pbm", r.pbm());
	});
	// Legacy widens only the clear, by 4 px (`endX += 4` in `OLED::scrollingAndBlinkingTimerEvent`).
	it("widens only the cleared rect for an explicit clear_pad_x, per legacy's clear-only +4px", _ {
		uitest::Rig48 r; widgets::core::ScrollText st;
		Rect rect{6, 14, 100, 9};
		// Simulate stray ink left just past the rect, as if a submenu icon area still held a
		// previous frame's pixels -- the case legacy's clear-only padding exists to erase.
		r.frame.pixel(rect.right() + 2, rect.y + 2);
		expect(r.lit(rect.right() + 2, rect.y + 2 + 5)).to_be_true();
		scroll_text(r.frame, rect, "SHORT", FontId::Apple7Padded, st, true, false, 4);
		expect(r.lit(rect.right() + 2, rect.y + 2 + 5)).to_be_false(); // erased by the wider clear
		expect(st.offset).to_equal(int16_t(0));                       // the pad never touches the text/scroll math
	});
});
DELUGE_SPEC(scroll_text_spec, scroll_text_w)
