/// @file
/// @brief The menu's range screen (`views::oled::menu_range`): both ends as the struct spells them with the edited one
///        inverted, the title alone for a range with no spelling, and a press reported as `entered`.

#include "ui/views/oled/menu.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/value_steps.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using deluge::ui::widgets::oled::RangeEdge;
namespace uitest = deluge::ui::test;

namespace {

const MenuRange kRange{.title = "KEY RANGE", .has_ends = true, .edge = RangeEdge::Right, .lower = "C#", .upper = "E"};

} // namespace

// clang-format off
describe views_oled_menu_range("ui::views::oled::menu_range", $ {
	it("draws the title and both ends, the right one inverted, on both panels", _ {
		uitest::Rig48 r48;
		menu_range(r48.frame, kRange);
		expect_golden(self, "ui/views/oled/menu_range_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		menu_range(r64.frame, kRange);
		expect_golden(self, "ui/views/oled/menu_range_64.pbm", r64.pbm());
	});

	it("draws the title alone for a range with no spelling, and reads no press", _ {
		uitest::Rig48 bare;
		bare.input.select_pressed = true;
		const widgets::core::Response resp = menu_range(bare.frame, {.title = "KEY RANGE"});
		expect(resp.entered).to_be_false();
		expect(bare.ctx.claims.select).to_be_false();
		uitest::Rig48 full;
		menu_range(full.frame, kRange);
		expect(bare.pbm()).not_().to_equal(full.pbm());
	});

	it("reads neither the turn nor the horizontal tick, and reports a press", _ {
		uitest::Rig48 r;
		r.input.turn = 2;
		r.input.horizontal = -1;
		r.input.select_pressed = true;
		const widgets::core::Response resp = menu_range(r.frame, kRange);
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
		expect(r.ctx.claims.horizontal).to_be_false();
	});
	it("draws the same with SELECT held and SHIFT, which are the scene's, and still reports a press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 held;
		
		(void)menu_range(quiet.frame, kRange);
		held.input.select_held = true;
		held.input.shift = true;
		held.input.select_pressed = true;
		const widgets::core::Response resp = menu_range(held.frame, kRange);
		expect(resp.entered).to_be_true();
		expect(held.pbm()).to_equal(quiet.pbm());
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_range_spec, views_oled_menu_range)
