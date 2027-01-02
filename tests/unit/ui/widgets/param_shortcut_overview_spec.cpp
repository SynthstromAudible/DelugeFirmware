/// @file
/// @brief The automation overview's pad colours against main's `AutomationView::renderAutomationOverview`
///        (`origin/main:src/deluge/gui/views/automation_view.cpp`): its fixed colours, and the CC gradient at
///        values worked by hand from main's expression and, over every real CC, against that expression as main
///        writes it.

#include "support/frames.h"

#include "support/printers/color_printer.h"

#include <cstdint>
#include <optional>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.param_shortcut_overview;

using deluge::ui::gfx::Color;

using namespace deluge::ui::widgets::grid;
namespace uitest = deluge::ui::test;

namespace {

/// @brief Main's pad colour for an unautomated MIDI CC, as `renderAutomationOverview` writes it:
///        `uint8_t colourOffset = (cc * 51) / (kNumRealCCNumbers - 1);` then `{2 + colourOffset, 53 - colourOffset,
///        2}`.
Color main_cc_colour(uint32_t cc) {
	constexpr uint32_t kNumRealCCNumbers = 120;
	const auto colourOffset = static_cast<uint8_t>((cc * 51) / (kNumRealCCNumbers - 1));
	return Color{.r = static_cast<uint8_t>(2 + colourOffset), .g = static_cast<uint8_t>(53 - colourOffset), .b = 2};
}

constexpr Color kMainGrey{.r = 7, .g = 7, .b = 7}; // main's `colors::grey`, `Color::monochrome(7)`
constexpr Color kBlack{};

} // namespace

// clang-format off
describe param_shortcut_overview_v("ui::widgets::grid param_shortcut_overview", $ {
	it("colours an automated pad {130, 120, 130}, whether or not it names a CC", _ {
		expect(shortcut_mark_colour(ShortcutMark::Automated, std::nullopt)).to_equal(Color{.r = 130, .g = 120, .b = 130});
		expect(shortcut_mark_colour(ShortcutMark::Automated, uint8_t{40})).to_equal(Color{.r = 130, .g = 120, .b = 130});
	});

	it("colours a present pad grey, and an absent one black even where it names a CC", _ {
		expect(shortcut_mark_colour(ShortcutMark::Present, std::nullopt)).to_equal(kMainGrey);
		expect(shortcut_mark_colour(ShortcutMark::Absent, std::nullopt)).to_equal(kBlack);
		expect(shortcut_mark_colour(ShortcutMark::Absent, uint8_t{40})).to_equal(kBlack);
	});

	it("colours a present CC's pad at main's gradient, worked by hand", _ {
		// o = cc * 51 / 119, rounded down: 0, 0, 1, 3, 25, 31, 50, 51
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{0})).to_equal(Color{.r = 2, .g = 53, .b = 2});
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{2})).to_equal(Color{.r = 2, .g = 53, .b = 2});
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{3})).to_equal(Color{.r = 3, .g = 52, .b = 2});
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{7})).to_equal(Color{.r = 5, .g = 50, .b = 2});
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{59})).to_equal(Color{.r = 27, .g = 28, .b = 2});
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{74})).to_equal(Color{.r = 33, .g = 22, .b = 2});
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{118})).to_equal(Color{.r = 52, .g = 3, .b = 2});
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{119})).to_equal(Color{.r = 53, .g = 2, .b = 2});
	});

	it("holds main's gradient for every real CC", _ {
		for (uint32_t cc = 0; cc < 120; ++cc) {
			expect(kCcGradient[cc]).to_equal(main_cc_colour(cc), "cc " + std::to_string(cc));
		}
	});

	it("colours a present pad past the real CCs grey: pitch bend, aftertouch and Y", _ {
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{120})).to_equal(kMainGrey);
		expect(shortcut_mark_colour(ShortcutMark::Present, uint8_t{122})).to_equal(kMainGrey);
	});

	it("paints each main pad its mark's colour, column first, row 0 at the bottom", _ {
		uitest::GridRig r;
		ShortcutOverview d;
		d.marks[8][7] = ShortcutMark::Automated;
		d.marks[6][3] = ShortcutMark::Present;
		d.marks[0][0] = ShortcutMark::Present;
		d.cc[0][0] = 0;
		d.marks[15][7] = ShortcutMark::Present;
		d.cc[15][7] = 119;
		d.marks[14][7] = ShortcutMark::Present;
		d.cc[14][7] = 120;
		param_shortcut_overview(r.frame, d);
		expect(r.grid.at(8, 7)).to_equal(Color{.r = 130, .g = 120, .b = 130});
		expect(r.grid.at(6, 3)).to_equal(kMainGrey);
		expect(r.grid.at(0, 0)).to_equal(Color{.r = 2, .g = 53, .b = 2});
		expect(r.grid.at(15, 7)).to_equal(Color{.r = 53, .g = 2, .b = 2});
		expect(r.grid.at(14, 7)).to_equal(kMainGrey);
		expect(r.grid.at(7, 7)).to_equal(kBlack);
		expect(r.grid.at(16, 0)).to_equal(kBlack);
		expect_golden(self, "ui/widgets/param_shortcut_overview.state", r.state());
	});
});
// clang-format on

DELUGE_SPEC(param_shortcut_overview_spec, param_shortcut_overview_v)
