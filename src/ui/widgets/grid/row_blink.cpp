module deluge.ui.widgets.grid.row_blink;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.frame;

namespace deluge::ui::widgets::grid {

void row_blink(GridFrame& f, int32_t x, int32_t y, gfx::Color row_colour, bool flash_on) {
	if (flash_on) {
		(void)f.pad(x, y, row_colour.for_blur());
	}
}

} // namespace deluge::ui::widgets::grid
