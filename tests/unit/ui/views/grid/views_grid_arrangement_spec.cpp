#include "unit/ui/widgets/support/frames.h"

#include "support/printers/color_printer.h"
#include <array>
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.instance_row;
import deluge.ui.widgets.grid.sidebar;
import deluge.ui.views.grid.arrangement;

using deluge::ui::gfx::Color;

using namespace deluge::ui::views::grid;
using namespace deluge::ui::widgets::grid;
namespace uitest = deluge::ui::test;
namespace palette = deluge::ui::gfx::colors;

namespace {
constexpr Color kSection = Color{0, 200, 80};
} // namespace

// clang-format off
describe arrangement_v("ui::views::grid::arrangement", $ {
	it("paints each row's instances bottom up and leaves an empty row black", _ {
		uitest::GridRig r;
		const std::array spans{InstanceSpan{.head = 0, .end = 4, .colour = kSection}};
		Arrangement d;
		d.rows[0] = InstanceRow{.spans = spans};
		arrangement(r.frame, d);
		expect(r.grid.at(0, 0)).to_equal(kSection);
		expect(r.grid.at(0, 1)).to_equal(palette::black);
		expect_golden(self, "ui/views/grid/arrangement_one_row.state", r.state());
	});

	it("greys the columns of negative time on every row, over any instance covering them", _ {
		uitest::GridRig r;
		const std::array spans{InstanceSpan{.head = 2, .end = 5, .colour = kSection}};
		Arrangement d;
		d.negative_columns = 2;
		d.rows[4] = InstanceRow{.spans = spans};
		const std::array covering{InstanceSpan{.head = 0, .end = 4, .colour = kSection}};
		d.rows[6] = InstanceRow{.spans = covering};
		arrangement(r.frame, d);
		expect(r.grid.at(2, 6)).to_equal(kSection.for_blur().dim(3));
		for (int32_t y = 0; y < 8; ++y) {
			expect(r.grid.at(0, y)).to_equal(palette::grey);
			expect(r.grid.at(1, y)).to_equal(palette::grey);
		}
		expect(r.grid.at(2, 4)).to_equal(kSection);
		expect_golden(self, "ui/views/grid/arrangement_negative.state", r.state());
	});

	it("paints the sidebar's status and audition columns", _ {
		uitest::GridRig r;
		Arrangement d;
		d.sidebar.left[3] = StatusPad{.active = true};
		d.sidebar.right[3] = palette::red;
		arrangement(r.frame, d);
		expect(r.grid.at(16, 3)).to_equal(status_colour(StatusPad{.active = true}, kDefaultStatusColours));
		expect(r.grid.at(17, 3)).to_equal(palette::red);
	});

	it("paints a track's mute square with the arranger's colours", _ {
		uitest::GridRig r;
		Arrangement d;
		d.sidebar.left[0] = TrackStatusPad{};
		d.sidebar.left[1] = TrackStatusPad{.muted = true};
		d.sidebar.left[2] = TrackStatusPad{.soloing = true, .muted = true};
		d.sidebar.left[3] = TrackStatusPad{.any_soloing = true};
		arrangement(r.frame, d);
		expect(r.grid.at(16, 0)).to_equal(palette::enabled);
		expect(r.grid.at(16, 1)).to_equal(palette::muted);
		expect(r.grid.at(16, 2)).to_equal(palette::blue);
		expect(r.grid.at(16, 3)).to_equal(palette::enabled.dull());
		expect_golden(self, "ui/views/grid/arrangement_sidebar.state", r.state());
	});
});
// clang-format on

DELUGE_SPEC(views_grid_arrangement_spec, arrangement_v)
