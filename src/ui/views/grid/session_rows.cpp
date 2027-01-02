module deluge.ui.views.grid.session_rows;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.frame;
import deluge.ui.views.grid.track_sidebar;

namespace deluge::ui::views::grid {

void session_rows(widgets::grid::GridFrame& f, const SessionRows& d) {
	for (int32_t y = 0; y < 8; ++y) {
		const std::optional<SessionRow>& row = d.rows[y];
		for (int32_t x = 0; x < 16; ++x) {
			gfx::Color colour = gfx::colors::black;
			if (row) {
				if (row->input_learned_flash) {
					// Half brightness: a whole row of pink is a lot of lit pads.
					colour = gfx::colors::midi_command.dim();
				}
				else {
					colour = row->input_learning_dim ? row->pads[x].dim() : row->pads[x];
				}
			}
			(void)f.pad(x, y, colour);
		}
	}
	track_sidebar(f, d.sidebar);
}

} // namespace deluge::ui::views::grid
