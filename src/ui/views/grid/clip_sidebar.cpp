#include "ui/views/grid/clip_sidebar.h"

#include "ui/gfx/grid/pad_grid.h"
#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/row_blink.h"
#include "ui/widgets/grid/sidebar.h"
#include <array>
#include <cstdint>

namespace deluge::ui::views::grid {

void clip_sidebar(widgets::grid::GridFrame& f, int32_t main_cols, const ClipSidebar& d) {
	const std::array<RGB, gfx::grid::kDelugeGrid.rows> black{};
	widgets::grid::sidebar_columns(f, black, black);
	if (d.rows) {
		for (int32_t y = 0; y < gfx::grid::kDelugeGrid.rows; y++) {
			const ClipSidebarRow& row = (*d.rows)[y];
			if (row.mute) {
				(void)widgets::grid::status_pad(f, main_cols, y, *row.mute, d.status);
			}
			(void)widgets::grid::audition_pad(f, main_cols + 1, y, row.audition);
			if (row.blink) {
				widgets::grid::row_blink(f, main_cols + 1, y, row.audition.row_colour, row.flash_on);
			}
		}
	}
	if (d.macros) {
		widgets::grid::macros(f, main_cols, d.cells, -1);
	}
}

} // namespace deluge::ui::views::grid
