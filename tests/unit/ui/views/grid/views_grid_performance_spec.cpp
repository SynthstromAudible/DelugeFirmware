/// @file
/// @brief The performance view's main pads (`views::grid::performance_pads`): each pad the colour the present step
///        chose, the sidebar left alone.

#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rect.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/views/grid/performance.h"
#include "ui/widgets/grid/frame.h"
#include "unit/ui/widgets/support/frames.h"

#include "support/printers/rgb_printer.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::views::grid;
using deluge::ui::widgets::grid::GridFrame;
namespace colours = deluge::gui::colours;
namespace uitest = deluge::ui::test;

// clang-format off
describe views_grid_performance("ui::views::grid::performance_pads", $ {
	it("paints each main pad its chosen colour and leaves the sidebar alone", _ {
		PerformancePads d{};
		d.colour[0][0] = colours::red;
		d.colour[15][7] = colours::blue;
		d.colour[3][4] = RGB{130, 120, 130};
		uitest::GridRig r;
		r.frame.region(deluge::ui::gfx::grid::Rect{0, 0, 16, 8}, [&](GridFrame& main) { performance_pads(main, d); });
		expect(r.grid.at(0, 0)).to_equal(RGB{colours::red});
		expect(r.grid.at(15, 7)).to_equal(RGB{colours::blue});
		expect(r.grid.at(3, 4)).to_equal((RGB{130, 120, 130}));
		expect(r.grid.at(5, 5)).to_equal(RGB{});
		expect(r.grid.at(16, 0)).to_equal(RGB{});
	});
});
// clang-format on

DELUGE_SPEC(views_grid_performance_spec, views_grid_performance)
