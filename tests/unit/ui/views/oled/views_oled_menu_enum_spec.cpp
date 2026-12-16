/// @file
/// @brief The menu's enumeration page (`views::oled::menu_enum`): the window around the struct's option, never its
///        turn, and a press reported as `entered`.

#include "ui/views/oled/menu.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include <cstdint>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using deluge::ui::widgets::core::ListState;
using deluge::ui::widgets::core::ScrollText;
namespace uitest = deluge::ui::test;

namespace {

const std::string_view kNames[] = {"SINE", "TRIANGLE", "SQUARE", "SAW", "ANALOG SQUARE", "ANALOG SAW", "WAVETABLE"};
const MenuEnum kEnum{.title = "TYPE", .index = 4, .names = kNames};

} // namespace

// clang-format off
describe views_oled_menu_enum("ui::views::oled::menu_enum", $ {
	it("draws the title and the window around the option on both panels", _ {
		uitest::Rig48 r48;
		ListState s48{};
		ScrollText c48{};
		menu_enum(r48.frame, kEnum, s48, c48);
		expect_golden(self, "ui/views/oled/menu_enum_48.pbm", r48.pbm());
		expect(int32_t{s48.cursor}).to_equal(4);
		uitest::Rig64 r64;
		ListState s64{};
		ScrollText c64{};
		menu_enum(r64.frame, kEnum, s64, c64);
		expect_golden(self, "ui/views/oled/menu_enum_64.pbm", r64.pbm());
	});

	it("leaves the turn unclaimed, and reports a press", _ {
		uitest::Rig48 r;
		ListState s{};
		ScrollText c{};
		r.input.turn = 1;
		r.input.select_pressed = true;
		const widgets::core::Response resp = menu_enum(r.frame, kEnum, s, c);
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
		expect(int32_t{s.cursor}).to_equal(4);
	});
	it("draws the same with SELECT held and SHIFT, which are the scene's, and still reports a press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 held;
		ListState s{};
		ScrollText c{};
		(void)menu_enum(quiet.frame, kEnum, s, c);
		held.input.select_held = true;
		held.input.shift = true;
		held.input.select_pressed = true;
		const widgets::core::Response resp = menu_enum(held.frame, kEnum, s, c);
		expect(resp.entered).to_be_true();
		expect(held.pbm()).to_equal(quiet.pbm());
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_enum_spec, views_oled_menu_enum)
