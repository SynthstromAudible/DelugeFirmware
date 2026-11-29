#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/performance/performance_scene.h"

#include "gui/l10n/strings.h"

namespace deluge::ui::scenes::performance {

namespace {

std::string_view word(deluge::l10n::String id) {
	return deluge::ui::scenes::text_lookup(static_cast<uint16_t>(id));
}

/// @brief The lit row's colour, as `PerformanceView::renderRow` paints it.
constexpr RGB kLitRow{130, 120, 130};

} // namespace

deluge::ui::views::oled::PerformanceDisplay PerformanceScene::present_display() const {
	using deluge::l10n::String;
	using Kind = deluge::ui::views::oled::PerformanceDisplay::Kind;
	if (state_.mode == EditingMode::Off) {
		return {.kind = Kind::View, .title = word(String::STRING_FOR_PERFORM_VIEW)};
	}
	return {.kind = Kind::Editing,
	        .title = word(String::STRING_FOR_PERFORM_VIEW),
	        .mode = word(state_.mode == EditingMode::Param ? String::STRING_FOR_PERFORM_EDIT_PARAM
	                                                       : String::STRING_FOR_PERFORM_EDIT_VALUE),
	        .editor = word(String::STRING_FOR_PERFORM_EDITOR)};
}

deluge::ui::views::grid::PerformancePads PerformanceScene::present_pads() const {
	deluge::ui::views::grid::PerformancePads out{};
	for (size_t x = 0; x < kColumns; x++) {
		const ColumnLayout& layout = state_.layout[x];
		const ColumnPress& press = state_.press[x];
		for (size_t y = 0; y < kRows; y++) {
			if (!layout.param) {
				continue; // black
			}
			// `renderRow`: the column's colour while a latched press sets its value, its tail otherwise; the lit row
			// grey-white outside param editing.
			RGB pixel = press.lit_row && !press.held ? layout.colour : layout.tail;
			if (state_.mode != EditingMode::Param && press.lit_row && *press.lit_row == static_cast<int8_t>(y)) {
				pixel = kLitRow;
			}
			out.colour[x][y] = pixel;
		}
	}
	return out;
}

} // namespace deluge::ui::scenes::performance
