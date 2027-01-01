module deluge.ui.views.grid.arrangement;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.instance_row;
import deluge.ui.views.grid.track_sidebar;

namespace deluge::ui::views::grid {

void arrangement_main(widgets::grid::GridFrame& f, const Arrangement& d) {
	const int32_t grey_columns = std::clamp(d.negative_columns, 0, widgets::grid::kInstanceRowColumns);
	for (int32_t y = 0; y < static_cast<int32_t>(d.rows.size()); ++y) {
		widgets::grid::instance_row(f, y, d.rows[y]);
		for (int32_t x = 0; x < grey_columns; ++x) {
			(void)f.pad(x, y, gfx::colors::grey);
		}
	}
}

void arrangement(widgets::grid::GridFrame& f, const Arrangement& d) {
	arrangement_main(f, d);
	track_sidebar(f, d.sidebar);
}

} // namespace deluge::ui::views::grid
