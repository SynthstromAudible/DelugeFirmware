module deluge.ui.views.oled.slicer_count;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.popup;

namespace deluge::ui::views::oled {

void slicer_count(widgets::oled::OledFrame& f, const SlicerCount& d) {
	widgets::oled::count_window(f, d.label, d.digits);
}

} // namespace deluge::ui::views::oled
