#include "ui/views/oled/menu.h"

#include "ui/gfx/oled/font.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/oled/text.h"

namespace deluge::ui::views::oled {

widgets::core::Response menu_list(widgets::oled::OledFrame& f, const MenuList& m, widgets::core::ListState& state,
                                  widgets::core::ScrollText& scroll) {
	widgets::oled::title(f, m.title);
	// `menu_rect(f)` is the legacy-reproducing rect (`menu_rect` in `ui/widgets/oled/list.h`), never a hand-computed
	// one.
	return widgets::oled::list(f, widgets::oled::menu_rect(f), state, m.rows, scroll);
}

MenuColumnsResponse menu_columns(widgets::oled::OledFrame& f, const MenuColumns& m,
                                 widgets::core::ColumnsState& state) {
	MenuColumnsResponse r{};
	// `f.bounds()`, not `menu_rect(f)`: `columns` owns the whole panel including its own title band.
	r.page = widgets::oled::columns(f, f.bounds(), state, m.cols, m.title, m.page);
	// `columns` claims the press only for a submenu column (`columns` in `ui/widgets/oled/columns.cpp`), so a press on
	// a value column is read here for the scene to answer.
	if (!m.cols.empty()) {
		const int32_t last = static_cast<int32_t>(m.cols.size()) - 1;
		const int32_t settled = state.focused < 0 ? 0 : (state.focused > last ? last : state.focused);
		if (!m.cols[static_cast<size_t>(settled)].is_submenu) {
			r.value_press = widgets::oled::select_press(f).entered;
		}
	}
	return r;
}

widgets::core::Response menu_int(widgets::oled::OledFrame& f, const MenuInt& m, widgets::core::ScrollText& scroll) {
	widgets::oled::title(f, m.title);
	if (m.has_lines) {
		widgets::oled::int_lines(f, m.lines, scroll);
		return widgets::oled::select_press(f);
	}
	// `f.bounds()`, not `menu_rect(f)`: `show_int` places its digits at a rect-relative `kValueY` calibrated for the
	// whole panel; `menu_rect` would add `Style::menu_base_y` on top and clip the huge digits off the bottom edge.
	return widgets::oled::show_int(f, f.bounds(), m.value, m.range, m.look);
}

widgets::core::Response menu_decimal(widgets::oled::OledFrame& f, const MenuDecimal& m, widgets::core::Blink& blink) {
	widgets::oled::title(f, m.title);
	// `f.bounds()`: `show_decimal` draws at a canvas-absolute y and honours the rect horizontally only.
	return widgets::oled::show_decimal(f, f.bounds(), m.value, m.places, m.edit_pos, blink, m.tick, m.word);
}

widgets::core::Response menu_enum(widgets::oled::OledFrame& f, const MenuEnum& m, widgets::core::ListState& state,
                                  widgets::core::ScrollText& scroll) {
	widgets::oled::title(f, m.title);
	return widgets::oled::show_enum(f, widgets::oled::menu_rect(f), m.index, m.names, state, scroll);
}

widgets::core::Response menu_toggle(widgets::oled::OledFrame& f, const MenuToggle& m,
                                    widgets::core::ScrollText& scroll) {
	widgets::oled::title(f, m.title);
	return widgets::oled::show_toggle(f, widgets::oled::menu_rect(f), m.value, m.off, m.on, scroll);
}

widgets::core::Response menu_range(widgets::oled::OledFrame& f, const MenuRange& m) {
	widgets::oled::title(f, m.title);
	if (!m.has_ends) {
		return {};
	}
	// `f.bounds()`, for `menu_int`'s reason: `show_range` places its digits at a rect-relative `kValueY` calibrated for
	// the whole panel.
	return widgets::oled::show_range(f, f.bounds(), m.edge, m.lower, m.upper);
}

widgets::core::Response menu_sync_level(widgets::oled::OledFrame& f, const MenuSyncLevel& m) {
	widgets::oled::title(f, m.title);
	// The Big face (`MetricBold13`), not `value_font`: legacy draws this one smaller at its own baseline
	// (`kSyncValueY`), and `Style` carries no field for it. No band clear: the shell clears the canvas before any scene
	// draws, as legacy's `SyncLevel::drawPixelsForOled` relies on too.
	constexpr gfx::oled::FontId kFont = gfx::oled::FontId::MetricBold13;
	const gfx::oled::Rect band{f.bounds().x, f.bounds().y + widgets::core::kSyncValueY, f.bounds().w,
	                           widgets::oled::text_height_for(kFont)};
	widgets::oled::text(f, band, m.name, {.font = kFont, .align = widgets::oled::Align::Centre});
	return widgets::oled::select_press(f);
}

} // namespace deluge::ui::views::oled
