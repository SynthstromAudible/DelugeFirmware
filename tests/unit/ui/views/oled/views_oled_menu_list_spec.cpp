/// @file
/// @brief The menu's vertical page view (`views::oled::menu_list`): its title and rows from a literal struct, the
///        cursor walked by the select turn and a press reported as `entered`.

#include "ui/views/oled/menu.h"
#include "unit/ui/gfx/support/golden.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <array>

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using deluge::ui::widgets::core::ListState;
using deluge::ui::widgets::core::ScrollText;
using deluge::ui::widgets::oled::ListRow;
namespace uitest = deluge::ui::test;

namespace {

const std::array<ListRow, 7> kRows{ListRow{.label = "OSC1"},  ListRow{.label = "OSC2"},   ListRow{.label = "FM MOD1"},
                                   ListRow{.label = "NOISE"}, ListRow{.label = "MASTER"}, ListRow{.label = "LPF"},
                                   ListRow{.label = "HPF"}};
const MenuList kList{.title = "SOUND", .rows = kRows};

} // namespace

// clang-format off
describe views_oled_menu_list("ui::views::oled::menu_list", $ {
	it("draws the page on both panels, the cursor on the third row", _ {
		uitest::Rig48 r48;
		ListState s48{.cursor = 2};
		ScrollText sc48{};
		menu_list(r48.frame, kList, s48, sc48);
		expect_golden(self, "ui/views/oled/menu_list_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		ListState s64{.cursor = 2};
		ScrollText sc64{};
		menu_list(r64.frame, kList, s64, sc64);
		expect_golden(self, "ui/views/oled/menu_list_64.pbm", r64.pbm());
	});

	it("walks its cursor with the select turn, claiming it", _ {
		uitest::Rig48 r;
		ListState s{.cursor = 2};
		ScrollText sc{};
		r.input.turn = 1;
		const widgets::core::Response resp = menu_list(r.frame, kList, s, sc);
		expect(int32_t{s.cursor}).to_equal(3);
		expect(resp.changed).to_be_true();
		expect(r.ctx.claims.turn).to_be_true();
	});

	it("reports a select press as entered", _ {
		uitest::Rig48 r;
		ListState s{.cursor = 2};
		ScrollText sc{};
		r.input.select_pressed = true;
		expect(menu_list(r.frame, kList, s, sc).entered).to_be_true();
	});
	it("draws the same with SELECT held and SHIFT, which are the scene's, and still reports a press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 held;
		ListState s{.cursor = 2};
		ScrollText sc{};
		(void)menu_list(quiet.frame, kList, s, sc);
		held.input.select_held = true;
		held.input.shift = true;
		held.input.select_pressed = true;
		const widgets::core::Response resp = menu_list(held.frame, kList, s, sc);
		expect(resp.entered).to_be_true();
		expect(held.pbm()).to_equal(quiet.pbm());
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_list_spec, views_oled_menu_list)
