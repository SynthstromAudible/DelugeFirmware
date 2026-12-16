/// @file
/// @brief The menu's sync level screen (`views::oled::menu_sync_level`): the value's name centred in the Big face,
///        and a press reported as `entered`.

#include "ui/views/oled/menu.h"
#include "ui/widgets/core/response.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
namespace uitest = deluge::ui::test;

// clang-format off
describe views_oled_menu_sync_level("ui::views::oled::menu_sync_level", $ {
	it("draws the title and the name on both panels", _ {
		uitest::Rig48 r48;
		menu_sync_level(r48.frame, {.title = "SWING INTERVAL", .name = "16TH"});
		expect_golden(self, "ui/views/oled/menu_sync_level_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		menu_sync_level(r64.frame, {.title = "SWING INTERVAL", .name = "16TH"});
		expect_golden(self, "ui/views/oled/menu_sync_level_64.pbm", r64.pbm());
	});

	it("leaves the turn unclaimed, and reports a press", _ {
		uitest::Rig48 r;
		r.input.turn = 1;
		r.input.select_pressed = true;
		const widgets::core::Response resp = menu_sync_level(r.frame, {.title = "SWING INTERVAL", .name = "OFF"});
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
	});
	it("draws the same with SELECT held and SHIFT, which are the scene's, and still reports a press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 held;
		
		(void)menu_sync_level(quiet.frame, {.title = "SWING INTERVAL", .name = "16TH"});
		held.input.select_held = true;
		held.input.shift = true;
		held.input.select_pressed = true;
		const widgets::core::Response resp = menu_sync_level(held.frame, {.title = "SWING INTERVAL", .name = "16TH"});
		expect(resp.entered).to_be_true();
		expect(held.pbm()).to_equal(quiet.pbm());
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_sync_level_spec, views_oled_menu_sync_level)
