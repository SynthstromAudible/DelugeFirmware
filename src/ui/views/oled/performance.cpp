#include "ui/views/oled/performance.h"

#include "ui/widgets/core/metrics.h"
#include "ui/widgets/oled/text.h"

namespace deluge::ui::views::oled {

namespace {

/// @brief Draw @p s centred on row @p row (twelve pixels each) below the display's first row.
void centred(widgets::oled::OledFrame& f, int32_t first_y, int32_t row, std::string_view s) {
	const int32_t h = widgets::oled::text_height_for(f.style.row_font);
	widgets::oled::text(f, gfx::oled::Rect{f.bounds().x, first_y + row * 12, f.bounds().w, h}, s,
	                    widgets::oled::TextStyle{.font = f.style.row_font, .align = widgets::oled::Align::Centre});
}

} // namespace

void performance_display(widgets::oled::OledFrame& f, const PerformanceDisplay& d) {
	// `PerformanceView::renderViewDisplay` / `renderFXDisplay`: `OLED_MAIN_TOPMOST_PIXEL + 3` on a 48-row panel, `+ 12`
	// on a 64-row one; the frame's origin already carries the topmost pixel.
	const bool tall = f.style.menu_base_y == widgets::core::kMenuBaseY64;
	const int32_t first_y = f.bounds().y + (tall ? 12 : 3);
	switch (d.kind) {
	case PerformanceDisplay::Kind::View:
		centred(f, first_y, 1, d.title);
		break;
	case PerformanceDisplay::Kind::Editing:
		centred(f, first_y, 0, d.title);
		centred(f, first_y, 1, d.mode);
		centred(f, first_y, 2, d.editor);
		break;
	case PerformanceDisplay::Kind::Fx:
		centred(f, first_y, 0, d.name);
		centred(f, first_y, 2, d.value);
		break;
	case PerformanceDisplay::Kind::FxName:
		centred(f, first_y, 1, d.name);
		break;
	}
}

} // namespace deluge::ui::views::oled
