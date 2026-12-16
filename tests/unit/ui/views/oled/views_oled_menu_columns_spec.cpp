/// @file
/// @brief The menu's horizontal page view (`views::oled::menu_columns`): columns drawn from literal data, a press on a
/// submenu column reported by `columns` and one on a value
///        column reported as `value_press`.

#include "ui/views/oled/menu.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/columns.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include <array>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using deluge::ui::widgets::core::ColumnsState;
using deluge::ui::widgets::oled::Column;
using deluge::ui::widgets::oled::text_column;
using deluge::ui::widgets::oled::TextColumn;
namespace uitest = deluge::ui::test;

namespace {

TextColumn kFreq{.value = "25"};
TextColumn kReso{.value = "10"};
TextColumn kMorph{.value = "0"};

const std::array<Column, 4> kCols{
    Column{.label = "FREQ", .render = &text_column, .ctx = &kFreq},
    Column{.label = "RESO", .render = &text_column, .ctx = &kReso},
    Column{.label = "MORPH", .render = &text_column, .ctx = &kMorph},
    Column{.label = "MODE", .is_submenu = true},
};
const MenuColumns kPage{.title = "LPF", .cols = kCols};

} // namespace

// clang-format off
describe views_oled_menu_columns("ui::views::oled::menu_columns", $ {
	it("draws the page on both panels, the third column focused", _ {
		uitest::Rig48 r48;
		ColumnsState s48{.focused = 2};
		menu_columns(r48.frame, kPage, s48);
		expect_golden(self, "ui/views/oled/menu_columns_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		ColumnsState s64{.focused = 2};
		menu_columns(r64.frame, kPage, s64);
		expect_golden(self, "ui/views/oled/menu_columns_64.pbm", r64.pbm());
	});

	it("leaves the turn unclaimed: a column's edit is the scene's", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 turned;
		ColumnsState s1{.focused = 1};
		ColumnsState s2{.focused = 1};
		turned.input.turn = 1;
		menu_columns(quiet.frame, kPage, s1);
		menu_columns(turned.frame, kPage, s2);
		expect(turned.ctx.claims.turn).to_be_false();
		expect(turned.pbm()).to_equal(quiet.pbm());
	});

	it("reports a press on a submenu column as entered, and on a value column as a value press", _ {
		uitest::Rig48 sub;
		ColumnsState on_sub{.focused = 3};
		sub.input.select_pressed = true;
		const MenuColumnsResponse a = menu_columns(sub.frame, kPage, on_sub);
		expect(a.page.entered).to_be_true();
		expect(a.value_press).to_be_false();

		uitest::Rig48 value;
		ColumnsState on_value{.focused = 0};
		value.input.select_pressed = true;
		const MenuColumnsResponse b = menu_columns(value.frame, kPage, on_value);
		expect(b.page.entered).to_be_false();
		expect(b.value_press).to_be_true();
	});
	it("draws the same with SELECT held and SHIFT, which are the scene's, and still reports a value press", _ {
		uitest::Rig48 quiet;
		uitest::Rig48 held;
		ColumnsState s1{.focused = 0};
		ColumnsState s2{.focused = 0};
		(void)menu_columns(quiet.frame, kPage, s1);
		held.input.select_held = true;
		held.input.shift = true;
		held.input.select_pressed = true;
		expect(menu_columns(held.frame, kPage, s2).value_press).to_be_true();
		expect(held.pbm()).to_equal(quiet.pbm());
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_columns_spec, views_oled_menu_columns)
