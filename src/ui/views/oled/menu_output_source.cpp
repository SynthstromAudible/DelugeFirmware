#include "ui/views/oled/menu_output_source.h"

import std.compat;

import deluge.ui.gfx.oled.font;
import deluge.ui.gfx.oled.geometry;
import deluge.ui.widgets.core.response;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.text;
import deluge.ui.widgets.oled.values;

namespace deluge::ui::views::oled {

widgets::core::Response menu_output_source(widgets::oled::OledFrame& f, const MenuOutputSource& m) {
	widgets::oled::title(f, m.title);

	// Laid out at legacy's own offsets from the top of the panel: 14 and 28, with 21 for the empty case.
	//
	// **`widgets::oled::output_name` is deliberately not used**, even though it is the port of the same two-line output
	// display (`ui/widgets/oled/misc.cppm`). Its rows are main's `View::drawOutputNameFromDetails`'s (12 and 30 on a
	// 64-row panel), and that display has no screen title above it; this page does, and at row 12 the type label would
	// collide with the title rule the profile puts at `menu_base_y`. Legacy's numbers clear it.
	//
	// They are also unconditional, on both panel geometries, because legacy's are: the item carries no
	// `#if OLED_MAIN_HEIGHT_PIXELS == 64` pair. Row 28 plus the 9-row title face still fits a 48-row panel.
	const gfx::oled::Rect area = f.bounds();
	const gfx::oled::FontId type_font = f.style.row_font;   // kTextSpacingX / kTextSpacingY
	const gfx::oled::FontId name_font = f.style.title_font; // kTextTitleSpacingX / kTextTitleSizeY
	const int32_t type_h = gfx::oled::font(type_font).line_height;
	const int32_t name_h = gfx::oled::font(name_font).line_height;

	if (!m.has_track) {
		widgets::oled::text(f, gfx::oled::Rect{area.x, area.y + 21, area.w, type_h}, m.empty,
		                    widgets::oled::TextStyle{.font = type_font, .align = widgets::oled::Align::Centre});
	}
	else {
		widgets::oled::text(f, gfx::oled::Rect{area.x, area.y + 14, area.w, type_h}, m.type,
		                    widgets::oled::TextStyle{.font = type_font, .align = widgets::oled::Align::Centre});
		// The name is centred when it fits, left-aligned when it does not (legacy arms a side scroller in that case,
		// which has no port).
		const bool fits = gfx::oled::string_width_px(m.name, name_font) <= area.w;
		widgets::oled::text(
		    f, gfx::oled::Rect{area.x, area.y + 28, area.w, name_h}, m.name,
		    widgets::oled::TextStyle{.font = name_font,
			                         .align = fits ? widgets::oled::Align::Centre : widgets::oled::Align::Left});
	}

	// `MenuItem::selectButtonPress`'s default is `nullptr` -- "go up a level" -- and the item does not override it.
	return widgets::oled::select_press(f);
}

} // namespace deluge::ui::views::oled
