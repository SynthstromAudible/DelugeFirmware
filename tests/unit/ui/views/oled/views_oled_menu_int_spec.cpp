/// @file
/// @brief The menu's integer screen (`views::oled::menu_int`): the value as the struct gives it, never its turn, and a
///        press reported as `entered`.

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
using deluge::ui::widgets::core::ScrollText;
namespace uitest = deluge::ui::test;

namespace {

const MenuInt kInt{.title = "SCREENSAVER", .value = 5, .range = {1, 60, 1}, .look = {.unit = "MIN"}};
const MenuInt kContinuous{.title = "UNISON NUM", .value = 3, .range = {1, 8, 1}, .look = {.continuous = true}};

} // namespace

// clang-format off
describe views_oled_menu_int("ui::views::oled::menu_int", $ {
	it("draws the title and the value on both panels", _ {
		uitest::Rig48 r48;
		ScrollText s48{};
		menu_int(r48.frame, kInt, s48);
		expect_golden(self, "ui/views/oled/menu_int_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		ScrollText s64{};
		menu_int(r64.frame, kInt, s64);
		expect_golden(self, "ui/views/oled/menu_int_64.pbm", r64.pbm());
	});

	it("draws a continuous value over its bar, unlike a plain one", _ {
		uitest::Rig48 plain;
		uitest::Rig48 bar;
		ScrollText s{};
		MenuInt flat = kContinuous;
		flat.look.continuous = false;
		menu_int(plain.frame, flat, s);
		menu_int(bar.frame, kContinuous, s);
		expect(plain.pbm()).not_().to_equal(bar.pbm());
	});

	it("draws the item's own lines in place of the digits", _ {
		uitest::Rig48 lines;
		uitest::Rig48 digits;
		ScrollText s{};
		MenuInt m = kInt;
		m.has_lines = true;
		m.lines = {.rows = {"INPUT DIFF OFF", "NONE", "CHANNEL"}, .number = "1"};
		menu_int(lines.frame, m, s);
		menu_int(digits.frame, kInt, s);
		expect(lines.pbm()).not_().to_equal(digits.pbm());
	});

	it("leaves the turn unclaimed and draws the same with one, and reports a press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 turned;
		ScrollText s{};
		menu_int(quiet.frame, kInt, s);
		turned.input.turn = 2;
		turned.input.select_pressed = true;
		const widgets::core::Response resp = menu_int(turned.frame, kInt, s);
		expect(resp.entered).to_be_true();
		expect(resp.changed).to_be_false();
		expect(turned.ctx.claims.turn).to_be_false();
		expect(turned.pbm()).to_equal(quiet.pbm());
	});
	it("draws the same with SELECT held and SHIFT, which are the scene's, and still reports a press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 held;
		ScrollText s{};
		(void)menu_int(quiet.frame, kInt, s);
		held.input.select_held = true;
		held.input.shift = true;
		held.input.select_pressed = true;
		const widgets::core::Response resp = menu_int(held.frame, kInt, s);
		expect(resp.entered).to_be_true();
		expect(held.pbm()).to_equal(quiet.pbm());
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_int_spec, views_oled_menu_int)
