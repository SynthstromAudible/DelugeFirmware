#include "support/grid_state.h"
#include "support/printers/color_printer.h"
#include "ui/gfx/grid/pad_grid.h"
#include <cstdint>

#include "cppspec.hpp"
#include "support/golden.h"
#include "support/spec_main.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

using namespace deluge::ui::gfx::grid;

// clang-format off
describe pad_grid("gfx::grid::PadGrid", $ {
	it("sizes itself from the dimensions and starts black and clean", _ {
		PadGrid g(kDelugeGrid);
		expect(g.dims().cols()).to_equal(uint16_t(18));
		expect(g.dirty_rows()).to_equal(0u);
		expect(g.at(17, 7)).to_equal(Color{0, 0, 0});
	});

	it("adds the column counts without wrapping", _ {
		// main_cols + sidebar_cols is up to 510: a uint8_t return would report 300 as 44, and
		// every in_range()/fill_rect() clip downstream would silently use that wrong width.
		// (Such a grid exceeds kMaxGridCols, so it is only ever a GridDimensions value here --
		// constructing a PadGrid from it trips the constructor's assert, by design.)
		expect(GridDimensions{200, 100, 8}.cols()).to_equal(uint16_t(300));
	});

	it("tracks dirty rows on set and ignores out-of-range writes", _ {
		PadGrid g(kDelugeGrid);
		g.set(3, 5, Color{255, 0, 0});
		expect(g.dirty_rows()).to_equal(1u << 5);
		g.set(18, 0, Color{1, 1, 1}); // one past the sidebar
		g.set(0, 8, Color{1, 1, 1});  // one past the last row
		expect(g.dirty_rows()).to_equal(1u << 5);
		g.clear_dirty();
		expect(g.dirty_rows()).to_equal(0u);
	});

	it("fills rectangles clipped to the grid", _ {
		PadGrid g(GridDimensions{4, 1, 3});
		g.fill_rect(3, 1, 10, 10, Color{0, 0, 9});
		expect(g.at(3, 1)).to_equal(Color{0, 0, 9});
		expect(g.at(4, 2)).to_equal(Color{0, 0, 9});
		expect(g.at(2, 1)).to_equal(Color{0, 0, 0});
		expect(g.dirty_rows()).to_equal((1u << 1) | (1u << 2));
	});

	it("dumps a golden state", _ {
		PadGrid g(kDelugeGrid);
		g.set(0, 0, Color{255, 0, 0});
		g.set(17, 7, Color{0, 255, 0});
		g.fill_rect(4, 3, 2, 2, Color{10, 20, 30});
		expect_golden(self, "gfx/grid/pad_grid_basic.state", grid_to_state(g));
	});
});

DELUGE_SPEC(pad_grid_spec, pad_grid)
