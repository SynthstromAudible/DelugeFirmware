module deluge.ui.views.oled.menu_readout;
import deluge.ui.gfx.oled.geometry;
import deluge.ui.widgets.core.metrics;
import deluge.ui.widgets.core.response;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.text;
import deluge.ui.widgets.oled.values;
import deluge.ui.gfx.oled.font;

namespace deluge::ui::views::oled {

widgets::core::Response menu_readout(widgets::oled::OledFrame& f, const MenuReadout& m) {
	widgets::oled::title(f, m.title);
	// `firmware::Version`/`battery::Level::drawPixelsForOled`'s shared `drawStringCentredShrinkIfNecessary(str, 22, 18,
	// 20)`: `ui/widgets/core/metrics.cppm`'s `kReadoutValueY` doc comment has the full derivation.
	const gfx::oled::Rect band{f.bounds().x, f.bounds().y + widgets::core::kReadoutValueY, f.bounds().w,
	                           gfx::oled::font(f.style.big_font).line_height};
	widgets::oled::text(f, band, m.text,
	                    {.font = f.style.big_font, .align = widgets::oled::Align::Centre, .shrink = true});
	// A leaf's select press leaves the item, as every other leaf's does.
	return widgets::oled::select_press(f);
}

} // namespace deluge::ui::views::oled
