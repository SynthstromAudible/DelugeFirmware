module deluge.ui.views.grid.clip_sidebar;
import std.compat;
import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.row_blink;
import deluge.ui.widgets.grid.sidebar;

namespace deluge::ui::views::grid {

void clip_sidebar(widgets::grid::GridFrame& f, int32_t main_cols, const ClipSidebar& d) {
	const std::array<gfx::Color, gfx::grid::kDelugeGrid.rows> black{};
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
