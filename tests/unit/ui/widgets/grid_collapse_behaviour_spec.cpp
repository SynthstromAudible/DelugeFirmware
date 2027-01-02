#include "support/frames.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
import deluge.ui.widgets.grid.row_collapse;

using deluge::ui::gfx::Color;
using namespace deluge::ui::widgets::grid;
namespace uitest = deluge::ui::test;

// Properties of a note-row collapse: a row moves in a straight line through pad rows from where it starts to where it
// ends, in step with the elapsed time, and never past its destination. Checked on the pad grid the frame paints, not on
// the pixels of any one step.

namespace {

constexpr int32_t kPadRows = 8;
constexpr int32_t kMainCols = 16;

/// One lit row, moving from pad row @p from to @p to, over the main pads only.
RowCollapse one_row(int8_t from, int8_t to) {
	RowCollapse s;
	s.moves[0] = RowMove{.from = from, .to = to};
	s.rows[0].fill(Color{200, 120, 40});
	s.rows[0][16] = Color{};
	begin_row_collapse(s, 1000);
	return s;
}

/// Where the row's light sits after @p ms: the pad rows it is drawn on, weighted by brightness, averaged.
double centroid_after(RowCollapse& s, uint32_t ms) {
	uitest::GridRig r;
	r.begin_tick(1000 + ms);
	const bool running = row_collapse(r.frame, s);
	double total = 0.0;
	double weighted = 0.0;
	for (int32_t y = 0; y < kPadRows; ++y) {
		for (int32_t x = 0; x < kMainCols; ++x) {
			const Color c = r.grid.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
			const double light = static_cast<double>(c.r) + c.g + c.b;
			total += light;
			weighted += light * y;
		}
	}
	return running && total > 0.0 ? weighted / total : -1.0;
}

} // namespace

// clang-format off
describe grid_collapse_behaviour("ui::widgets::grid::row_collapse moves", $ {
	it("places a row at its start, then in a straight line in step with the elapsed time", _ {
		for (const auto [from, to] : std::vector<std::pair<int8_t, int8_t>>{{1, 5}, {5, 1}}) {
			RowCollapse s = one_row(from, to);
			for (uint32_t ms = 0; ms < kRowCollapseMs; ms += kRowCollapseStepMs) {
				const double fraction = static_cast<double>(ms) / kRowCollapseMs;
				const double expected = from + (to - from) * fraction;
				expect(centroid_after(s, ms)).to_be_within(0.05).of(expected);
			}
		}
	});

	it("moves a row monotonically toward its destination and never past it", _ {
		for (const auto [from, to] : std::vector<std::pair<int8_t, int8_t>>{{1, 5}, {5, 1}}) {
			RowCollapse s = one_row(from, to);
			const double lo = std::min<double>(from, to) - 0.05;
			const double hi = std::max<double>(from, to) + 0.05;
			double previous = centroid_after(s, 0);
			for (uint32_t ms = 1; ms < kRowCollapseMs; ++ms) {
				const double now = centroid_after(s, ms);
				const double step = (to > from) ? now - previous : previous - now;
				to_be_at_least(expect(step), -0.05);
				to_be_at_least(expect(now), lo);
				to_be_at_most(expect(now), hi);
				previous = now;
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(grid_collapse_behaviour_spec, grid_collapse_behaviour)
