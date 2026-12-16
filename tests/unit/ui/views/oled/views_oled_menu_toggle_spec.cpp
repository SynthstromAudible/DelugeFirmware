/// @file
/// @brief The menu's toggle page (`views::oled::menu_toggle`): the two rows with the struct's value highlighted, and a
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

const MenuToggle kOn{.title = "OSC SYNC", .value = true, .off = "DISABLED", .on = "ENABLED"};

} // namespace

// clang-format off
describe views_oled_menu_toggle("ui::views::oled::menu_toggle", $ {
	it("draws the title and both rows, the value's highlighted, on both panels", _ {
		uitest::Rig48 r48;
		ScrollText s48{};
		menu_toggle(r48.frame, kOn, s48);
		expect_golden(self, "ui/views/oled/menu_toggle_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		ScrollText s64{};
		menu_toggle(r64.frame, kOn, s64);
		expect_golden(self, "ui/views/oled/menu_toggle_64.pbm", r64.pbm());
	});

	it("highlights the other row for the other value", _ {
		uitest::Rig48 on;
		uitest::Rig48 off;
		ScrollText s{};
		menu_toggle(on.frame, kOn, s);
		MenuToggle o = kOn;
		o.value = false;
		menu_toggle(off.frame, o, s);
		expect(on.pbm()).not_().to_equal(off.pbm());
	});

	it("leaves the turn unclaimed, and reports a press", _ {
		uitest::Rig48 r;
		ScrollText s{};
		r.input.turn = -1;
		r.input.select_pressed = true;
		const widgets::core::Response resp = menu_toggle(r.frame, kOn, s);
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
	});
	it("draws the same with SELECT held and SHIFT, which are the scene's, and still reports a press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 held;
		ScrollText s{};
		(void)menu_toggle(quiet.frame, kOn, s);
		held.input.select_held = true;
		held.input.shift = true;
		held.input.select_pressed = true;
		const widgets::core::Response resp = menu_toggle(held.frame, kOn, s);
		expect(resp.entered).to_be_true();
		expect(held.pbm()).to_equal(quiet.pbm());
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_toggle_spec, views_oled_menu_toggle)
