#include "ui/widgets/grid/vertical_transition.h"
#include "ui/gfx/grid/pad_grid.h"
#include "ui/widgets/grid/frame.h"

#include <algorithm>
#include <cstdint>

namespace deluge::ui::widgets::grid {

gfx::grid::PadGrid& begin_vertical(VerticalTransition& s, const gfx::grid::PadGrid& from, int8_t direction,
                                   uint32_t now_ms) {
	s.from.emplace(from);
	s.to.emplace(from.dims());
	s.direction = direction >= 0 ? 1 : -1;
	s.rows = static_cast<uint8_t>(from.dims().rows);
	s.start_ms = now_ms;
	s.active = true;
	return *s.to;
}

bool vertical_transition(GridFrame& f, VerticalTransition& s) {
	if (!s.active || !s.from.has_value() || !s.to.has_value() || s.rows == 0) {
		return false;
	}
	const uint32_t now = f.now_ms();
	const uint32_t steps = 1 + (now - s.start_ms) / kVerticalScrollStepMs;
	if (steps >= s.rows) {
		s.active = false;
		return false;
	}
	// After k steps (`renderScroll`'s `squaresScrolled`): going down, row y shows the old row y + k while that is on
	// the grid, and above it the new view's rows from its bottom; going up, the old row y - k, and below it the new
	// view's top rows.
	const auto k = static_cast<int32_t>(steps);
	const int32_t n = s.rows;
	const int32_t w = std::min<int32_t>(f.bounds().w, s.from->dims().cols());
	const int32_t h = std::min<int32_t>(f.bounds().h, n);
	for (int32_t y = 0; y < h; y++) {
		const int32_t src = s.direction > 0 ? y + k : y - k;
		const bool old = src >= 0 && src < n;
		const int32_t row = old ? src : (s.direction > 0 ? src - n : src + n);
		const gfx::grid::PadGrid& g = old ? *s.from : *s.to;
		for (int32_t x = 0; x < w; x++) {
			(void)f.pad(x, y, g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(row)));
		}
	}
	f.grid_gate().request_repaint_after(kVerticalScrollStepMs, now);
	return true;
}

} // namespace deluge::ui::widgets::grid
