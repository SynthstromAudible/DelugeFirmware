/// @file
/// @brief The performance view's main pads (`views::grid::performance_pads`): each pad the colour the present step
///        chose, the sidebar left alone.

#include "unit/ui/widgets/support/frames.h"

#include "support/printers/color_printer.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.frame;
import deluge.ui.views.grid.performance;

using deluge::ui::gfx::Color;

using namespace deluge::ui::views::grid;
using deluge::ui::widgets::grid::GridFrame;
namespace colors = deluge::ui::gfx::colors;
namespace uitest = deluge::ui::test;

// clang-format off
describe views_grid_performance("ui::views::grid::performance_pads", $ {
	it("paints each main pad its chosen colour and leaves the sidebar alone", _ {
		PerformancePads d{};
		d.colour[0][0] = colors::red;
		d.colour[15][7] = colors::blue;
		d.colour[3][4] = Color{130, 120, 130};
		uitest::GridRig r;
		r.frame.region(deluge::ui::gfx::grid::Rect{0, 0, 16, 8}, [&](GridFrame& main) { performance_pads(main, d); });
		expect(r.grid.at(0, 0)).to_equal(Color{colors::red});
		expect(r.grid.at(15, 7)).to_equal(Color{colors::blue});
		expect(r.grid.at(3, 4)).to_equal((Color{130, 120, 130}));
		expect(r.grid.at(5, 5)).to_equal(Color{});
		expect(r.grid.at(16, 0)).to_equal(Color{});
	});
});
// clang-format on

DELUGE_SPEC(views_grid_performance_spec, views_grid_performance)
