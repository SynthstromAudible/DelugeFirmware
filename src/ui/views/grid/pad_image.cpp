#include "ui/views/grid/pad_image.h"
#include "ui/gfx/grid/pad_grid.h"
#include "ui/widgets/grid/frame.h"

#include <algorithm>
#include <cstdint>

namespace deluge::ui::views::grid {

void pads(widgets::grid::GridFrame& f, const PadImage& d) {
	const int32_t rows = std::min<int32_t>(f.bounds().h, gfx::grid::kDelugeGrid.rows);
	const int32_t cols = std::min<int32_t>(f.bounds().w, gfx::grid::kDelugeGrid.main_cols);
	for (int32_t y = 0; y < rows; y++) {
		for (int32_t x = 0; x < cols; x++) {
			(void)f.pad(x, y, d.pads[y][x]);
		}
	}
}

void grid_image(widgets::grid::GridFrame& f, const gfx::grid::PadGrid& g) {
	const int32_t rows = std::min<int32_t>(f.bounds().h, g.dims().rows);
	const int32_t cols = std::min<int32_t>(f.bounds().w, g.dims().cols());
	for (int32_t y = 0; y < rows; y++) {
		for (int32_t x = 0; x < cols; x++) {
			(void)f.pad(x, y, g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y)));
		}
	}
}

} // namespace deluge::ui::views::grid
