module deluge.ui.views.grid.scroll_slide;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.scroll_transition;

namespace deluge::ui::views::grid {

bool scroll_slide(widgets::grid::GridFrame& main, widgets::grid::ScrollTransition& s) {
	return widgets::grid::scroll_transition(main, s);
}

} // namespace deluge::ui::views::grid
