/// @file
/// @brief The menu's decimal screen (`views::oled::menu_decimal`): the digits and the cursor where the struct puts
///        them, or a named value's word, and a press reported as `entered`.

#include "ui/views/oled/menu.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using deluge::ui::widgets::core::Blink;
namespace uitest = deluge::ui::test;

namespace {

const MenuDecimal kDecimal{.title = "TRANSPOSE", .value = 1234, .places = 2, .edit_pos = 2};

} // namespace

// clang-format off
describe views_oled_menu_decimal("ui::views::oled::menu_decimal", $ {
	it("draws the title, the digits and the lit cursor on both panels", _ {
		// A horizontal tick restarts the blink lit, so the cursor is drawn on this frame.
		MenuDecimal lit = kDecimal;
		lit.tick.cursor_moved = true;
		uitest::Rig48 r48;
		Blink b48{};
		menu_decimal(r48.frame, lit, b48);
		expect_golden(self, "ui/views/oled/menu_decimal_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		Blink b64{};
		menu_decimal(r64.frame, lit, b64);
		expect_golden(self, "ui/views/oled/menu_decimal_64.pbm", r64.pbm());
	});

	it("moves the cursor with the struct's edit place", _ {
		MenuDecimal a = kDecimal;
		a.tick.cursor_moved = true;
		MenuDecimal b = a;
		b.edit_pos = 0;
		uitest::Rig48 ra;
		uitest::Rig48 rb;
		Blink ba{};
		Blink bb{};
		menu_decimal(ra.frame, a, ba);
		menu_decimal(rb.frame, b, bb);
		expect(ra.pbm()).not_().to_equal(rb.pbm());
	});

	it("draws a named value's word with no cursor", _ {
		MenuDecimal named = kDecimal;
		named.word = "HZ/V";
		named.tick.cursor_moved = true;
		uitest::Rig48 r;
		Blink b{};
		menu_decimal(r.frame, named, b);
		expect(b.armed()).to_be_false();
	});

	it("reads neither the turn nor the horizontal tick, and reports a press", _ {
		uitest::Rig48 r;
		Blink b{};
		r.input.turn = 3;
		r.input.horizontal = 1;
		r.input.select_pressed = true;
		const widgets::core::Response resp = menu_decimal(r.frame, kDecimal, b);
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
		expect(r.ctx.claims.horizontal).to_be_false();
	});
	it("draws the same with SELECT held and SHIFT, which are the scene's, and still reports a press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 held;
		Blink b{};
		(void)menu_decimal(quiet.frame, kDecimal, b);
		held.input.select_held = true;
		held.input.shift = true;
		held.input.select_pressed = true;
		const widgets::core::Response resp = menu_decimal(held.frame, kDecimal, b);
		expect(resp.entered).to_be_true();
		expect(held.pbm()).to_equal(quiet.pbm());
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_decimal_spec, views_oled_menu_decimal)
