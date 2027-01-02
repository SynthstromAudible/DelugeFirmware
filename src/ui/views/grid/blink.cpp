module deluge.ui.views.grid.blink;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.shortcut_blink;

namespace deluge::ui::views::grid {

void blink(widgets::grid::GridFrame& f, const BlinkPads& d) {
	if (d.fire) {
		widgets::grid::fire_blink_step(f, d.plan, d.step);
	}
}

} // namespace deluge::ui::views::grid
