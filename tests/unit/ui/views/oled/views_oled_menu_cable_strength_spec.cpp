/// @file
/// @brief The menu's cable strength page (`views::oled::menu_cable_strength`): the routing diagram, the polarity switch
///        and the strength from a literal struct, never the turn, and a press reported as `entered`.

#include "ui/views/oled/menu_cables.h"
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

MenuCableStrength unipolar_velocity() {
	MenuCableStrength m{};
	m.stages[0] = "VELOCITY";
	m.stages[1] = "VOLUME";
	m.stage_count = 2;
	m.polarised = true;
	m.unipolar = true;
	m.value = 2500;
	m.edit_pos = 2;
	m.tick.cursor_moved = true; // the cursor lit on this frame
	return m;
}

} // namespace

// clang-format off
describe views_oled_menu_cable_strength("ui::views::oled::menu_cable_strength", $ {
	it("draws the diagram, the switch and the strength on both panels", _ {
		uitest::Rig48 r48;
		Blink b48{};
		menu_cable_strength(r48.frame, unipolar_velocity(), b48);
		expect_golden(self, "ui/views/oled/menu_cable_strength_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		Blink b64{};
		menu_cable_strength(r64.frame, unipolar_velocity(), b64);
		expect_golden(self, "ui/views/oled/menu_cable_strength_64.pbm", r64.pbm());
	});

	it("draws a source with no polarity as its one word, full width", _ {
		uitest::Rig48 polar;
		uitest::Rig48 plain;
		Blink b1{};
		Blink b2{};
		MenuCableStrength m = unipolar_velocity();
		menu_cable_strength(polar.frame, m, b1);
		m.polarised = false;
		m.only_polarity = "UNI";
		menu_cable_strength(plain.frame, m, b2);
		expect(polar.pbm()).not_().to_equal(plain.pbm());
	});

	it("leaves the turn and the horizontal tick unclaimed, and reports a press", _ {
		uitest::Rig48 r;
		Blink b{};
		r.input.turn = 1;
		r.input.horizontal = 1;
		r.input.select_pressed = true;
		const widgets::core::Response resp = menu_cable_strength(r.frame, unipolar_velocity(), b);
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
		expect(r.ctx.claims.horizontal).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_cable_strength_spec, views_oled_menu_cable_strength)
