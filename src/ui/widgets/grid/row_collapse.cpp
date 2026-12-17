#include "ui/widgets/grid/row_collapse.h"

#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/gfx/grid/tween.h"
#include "ui/widgets/grid/frame.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace deluge::ui::widgets::grid {

namespace {

constexpr int32_t kRows = 8;
constexpr int32_t kMute = 16;

using Image = std::array<std::array<RGB, kRowCollapseCols + 1>, kRows>;
using Occupancy = std::array<std::array<uint8_t, kRowCollapseCols + 1>, kRows>;

/// @brief Draw @p colour, a moving row's pad in column @p col, at @p progress of its move @p m: across the pad row its
///        position is in and the one above, weighted by the position's fraction.
void draw_moving(Image& image, Occupancy& occupancy, int32_t col, RGB colour, RowMove m, int32_t progress) {
	const int32_t position = (m.from * 65536) + ((m.to - m.from) * progress);
	const int32_t row = position >> 16;
	const int32_t lower = static_cast<uint16_t>(position);
	const int32_t upper = 65535 - lower;
	if (row >= 0 && row < kRows) {
		image[row][col] = gfx::grid::draw_square(colour, upper, image[row][col], &occupancy[row][col]);
	}
	if (row >= -1 && row < kRows - 1) {
		image[row + 1][col] = gfx::grid::draw_square(colour, lower, image[row + 1][col], &occupancy[row + 1][col]);
	}
}

} // namespace

int32_t row_collapse_progress(uint32_t elapsed_ms) {
	if (elapsed_ms >= kRowCollapseMs) {
		return 65536;
	}
	// elapsed * 65536 / 150 = elapsed * 32768 / 75; 3665038760 is 2^38 / 75 rounded up, exact for these elapsed times.
	return static_cast<int32_t>((static_cast<uint64_t>(elapsed_ms) * 32768U * 3665038760ULL) >> 38);
}

void begin_row_collapse(RowCollapse& s, uint32_t now_ms) {
	s.start_ms = now_ms;
	s.active = true;
}

bool row_collapse(GridFrame& f, RowCollapse& s) {
	if (!s.active) {
		return false;
	}
	const uint32_t now = f.now_ms();
	const int32_t progress = row_collapse_progress(now - s.start_ms);
	if (progress >= 65536) {
		s.active = false;
		return false;
	}
	const int32_t width = std::min<int32_t>(f.bounds().w, static_cast<int32_t>(kRowCollapseCols) + 1);
	const int32_t height = std::min<int32_t>(f.bounds().h, kRows);
	Image image{};
	Occupancy occupancy{};
	for (int32_t y = 0; y < kRows; ++y) {
		image[y][kMute] = deluge::gui::colours::enabled;
		occupancy[y][kMute] = 64;
	}
	for (int32_t col = 0; col < static_cast<int32_t>(kRowCollapseCols); ++col) {
		if (col < kMute && s.grey.test(static_cast<size_t>(col))) {
			for (int32_t y = 0; y < kRows; ++y) {
				image[y][col] = deluge::gui::colours::grey;
			}
			continue;
		}
		for (size_t i = 0; i < s.moves.size(); ++i) {
			const std::optional<RowMove>& move = s.moves[i];
			if (move.has_value() && s.rows[i][col] != RGB{}) {
				draw_moving(image, occupancy, col, s.rows[i][col], *move, progress);
			}
		}
	}
	for (int32_t y = 0; y < height; ++y) {
		for (int32_t x = 0; x < width; ++x) {
			(void)f.pad(x, y, image[y][x]);
		}
	}
	f.grid_gate().request_repaint_after(kRowCollapseStepMs, now);
	return true;
}

} // namespace deluge::ui::widgets::grid
