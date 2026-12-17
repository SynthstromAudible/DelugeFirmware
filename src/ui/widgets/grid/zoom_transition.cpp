#include "ui/widgets/grid/zoom_transition.h"
#include "ui/gfx/grid/pad_grid.h"
#include "ui/gfx/grid/tween.h"
#include "ui/widgets/grid/frame.h"

#include <algorithm>
#include <cstdint>

namespace deluge::ui::widgets::grid {

gfx::grid::PadGrid& begin_zoom(ZoomTransition& z, const gfx::grid::PadGrid& from, gfx::grid::ZoomParams params,
                               uint32_t now_ms) {
	z.from.emplace(from);
	z.to.emplace(from.dims());
	z.out.emplace(from.dims());
	z.params = params;
	z.start_ms = now_ms;
	z.stepped_ms = 0;
	z.stepped = false;
	z.active = true;
	return *z.to;
}

bool zoom_transition(GridFrame& f, ZoomTransition& z) {
	if (!z.active || !z.from.has_value() || !z.to.has_value() || !z.out.has_value()) {
		return false;
	}
	const uint32_t now = f.now_ms();
	const uint64_t progress = (static_cast<uint64_t>(now - z.start_ms) * 65536u) / z.length_ms;
	if (progress >= 65536u) {
		// `renderZoom`'s end: the mode exits and the view renders itself again.
		z.active = false;
		return false;
	}
	// The step is drawn when `renderZoom`'s refresh timer is due, not on every frame the shell draws for another
	// reason; the frames between show the step the timer last drew.
	const bool due = !z.stepped || now - z.stepped_ms >= kZoomStepMs;
	if (due) {
		z.params.t = static_cast<uint16_t>(progress);
		gfx::grid::zoom(*z.from, *z.to, z.params, *z.out);
		z.stepped_ms = now;
		z.stepped = true;
	}

	const gfx::grid::GridDimensions d = z.out->dims();
	const int32_t w = std::min<int32_t>(f.bounds().w, d.cols());
	const int32_t h = std::min<int32_t>(f.bounds().h, d.rows);
	for (int32_t y = 0; y < h; y++) {
		for (int32_t x = 0; x < w; x++) {
			(void)f.pad(x, y, z.out->at(static_cast<uint8_t>(x), static_cast<uint8_t>(y)));
		}
	}
	f.grid_gate().request_repaint_after(due ? kZoomStepMs : kZoomStepMs - (now - z.stepped_ms), now);
	return true;
}

} // namespace deluge::ui::widgets::grid
