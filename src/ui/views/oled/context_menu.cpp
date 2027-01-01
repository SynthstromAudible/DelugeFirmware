module deluge.ui.views.oled.context_menu;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.popup;

namespace deluge::ui::views::oled {

ContextMenuInput context_menu(widgets::oled::OledFrame& f, const ContextMenuWindow& w, widgets::core::ScrollText& row,
                              widgets::core::ScrollText& footer) {
	// The window's top lies above the root frame's visible top on the 48-row panel, so it is drawn on the panel.
	widgets::oled::OledFrame panel = widgets::oled::panel_frame(f);
	widgets::oled::option_window(panel, w.heading, w.options, w.selected, w.first, row, /*allow_motion=*/true,
	                             w.footer.value_or(std::string_view{}), &footer, w.footer_style);
	return {.accept = f.select_pressed(), .back = f.back_pressed()};
}

} // namespace deluge::ui::views::oled
