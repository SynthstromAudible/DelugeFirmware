#include "ui/views/oled/menu.h"

#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/geometry.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/column_drawings.h"
#include "ui/widgets/oled/columns.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/text.h"
#include "ui/widgets/oled/values.h"
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace deluge::ui::views::oled {

void menu_title(widgets::oled::OledFrame& f, std::string_view title) {
	widgets::oled::title(f, title);
}

widgets::core::Response menu_list(widgets::oled::OledFrame& f, const MenuList& m, widgets::core::ListState& state,
                                  widgets::core::ScrollText& scroll) {
	widgets::oled::title(f, m.title);
	// `menu_rect(f)` is the legacy-reproducing rect (`menu_rect` in `ui/widgets/oled/list.h`), never a hand-computed
	// one.
	widgets::core::Response r =
	    widgets::oled::list(f, widgets::oled::menu_rect(f), state, m.rows, scroll, /*allow_motion=*/true, m.accelerate);
	// `list` never reports `entered` on an empty span, so a list whose press goes up when empty reads it itself.
	if (m.rows.empty() && m.empty_press_enters) {
		r.entered = widgets::oled::select_press(f).entered;
	}
	return r;
}

void menu_page(widgets::oled::OledFrame& f, const MenuPage& m) {
	switch (m.kind) {
	case MenuPage::Kind::Envelope:
		widgets::oled::envelope_graph(f, m.envelope, m.focused);
		break;
	case MenuPage::Kind::Eq:
		widgets::oled::eq_graph(f, m.eq.bass, m.eq.treble, m.eq.bass_freq, m.eq.treble_freq, m.focused);
		break;
	case MenuPage::Kind::None:
		break;
	}
}

MenuColumnsResponse menu_columns(widgets::oled::OledFrame& f, const MenuColumns& m,
                                 widgets::core::ColumnsState& state) {
	MenuColumnsResponse r{};
	// A member drawn whole draws through `menu_page`, called back from inside `columns` (which still draws the title
	// and the page counter).
	widgets::oled::PageRender page{};
	if (m.page.kind != MenuPage::Kind::None) {
		page = {.draw = [](widgets::oled::OledFrame& frame, int32_t,
		                   const void* ctx) { menu_page(frame, *static_cast<const MenuPage*>(ctx)); },
		        .ctx = &m.page};
	}
	// `f.bounds()`, not `menu_rect(f)`: `columns` owns the whole panel including its own title band.
	r.page = widgets::oled::columns(f, f.bounds(), state, m.cols, m.title, page);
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
		// `focused`, as the number screen it stands in for reports it.
		return widgets::oled::select_press(f, /*focused=*/true);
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
