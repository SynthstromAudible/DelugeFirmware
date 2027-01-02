module deluge.ui.widgets.grid.mode_column;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.frame;

namespace deluge::ui::widgets::grid {

void mode_column(GridFrame& f, int32_t x, const ModeColumn& d) {
	namespace colors = deluge::ui::gfx::colors;
	for (int32_t y = 0; y < 8; ++y) {
		gfx::Color colour = colors::black;
		bool lit = false;
		switch (y) {
		case kLaunchModeRow:
			colour = colors::green;
			lit = d.active == GridMode::Launch;
			break;
		case kEditModeRow:
			colour = colors::blue;
			lit = d.active == GridMode::Edit;
			break;
		case kLoopRow:
			if (d.loop_pads) {
				colour = colors::red;
				lit = d.loop_held;
			}
			break;
		case kLayeringRow:
			if (d.loop_pads) {
				colour = colors::magenta;
				lit = d.layering_held;
			}
			break;
		default:
			break;
		}
		(void)f.pad(x, y, colour.adjust(255, lit ? 1 : 8));
	}
}

} // namespace deluge::ui::widgets::grid
