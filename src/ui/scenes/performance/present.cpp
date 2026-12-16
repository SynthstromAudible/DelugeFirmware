#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/performance/performance_scene.h"

#include "gui/l10n/strings.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/views/grid/performance.h"
#include "ui/views/oled/performance.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace deluge::ui::scenes::performance {

namespace {

std::string_view word(deluge::l10n::String id) {
	return deluge::ui::scenes::text_lookup(static_cast<uint16_t>(id));
}

/// @brief `renderFXDisplay`'s value: a quantized stutter's length, else the number.
std::string_view stutter_length(int32_t knob_pos) {
	if (knob_pos < -39) {
		return "4ths";
	}
	if (knob_pos < -14) {
		return "8ths";
	}
	if (knob_pos < 14) {
		return "16ths";
	}
	if (knob_pos < 39) {
		return "32nds";
	}
	return "64ths";
}

/// @brief The lit row's colour, as `PerformanceView::renderRow` paints it.
constexpr RGB kLitRow{130, 120, 130};

} // namespace

std::string_view PerformanceScene::fx_value_text(const FxDisplay& fx) const {
	if (fx.quantized) {
		return stutter_length(fx.value);
	}
	const std::to_chars_result r = std::to_chars(fx_value_.data(), fx_value_.data() + fx_value_.size(), fx.value);
	return {fx_value_.data(), static_cast<size_t>(r.ptr - fx_value_.data())};
}

deluge::ui::views::oled::PerformanceDisplay PerformanceScene::present_display() const {
	using deluge::l10n::String;
	using Kind = deluge::ui::views::oled::PerformanceDisplay::Kind;
	if (state_.fx_display && ports_ != nullptr && ports_->performance != nullptr) {
		const FxDisplay& fx = *state_.fx_display;
		const std::string_view name = ports_->performance->name(fx.param);
		if (state_.mode == EditingMode::Param) {
			return {.kind = Kind::FxName, .name = name};
		}
		return {.kind = Kind::Fx, .name = name, .value = fx_value_text(fx)};
	}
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
			if (!layout.param && state_.mode != EditingMode::Param) {
				continue; // black
			}
			// `renderRow`: the column's colour while a latched press sets its value, its tail otherwise; the lit row
			// grey-white outside param editing.
			RGB pixel = press.current_knob_pos && !press.latched ? layout.colour : layout.tail;
			if (state_.mode != EditingMode::Param && press.current_knob_pos
			    && *press.current_knob_pos == layout.row_values[y] && press.row == static_cast<int8_t>(y)) {
				pixel = kLitRow;
			}
			if (state_.mode == EditingMode::Param) {
				// The param editor: each shortcut pad lit while a column has its param, grey otherwise; the columns
				// holding the picked param in their colour.
				if (const SongParam* p = shortcut_at(static_cast<int32_t>(x), static_cast<int32_t>(y))) {
					pixel = param_assigned(p->param) ? kLitRow : deluge::gui::colours::grey;
				}
				if (state_.first_press.active && layout.param == state_.first_press.param) {
					pixel = layout.colour;
				}
			}
			out.colour[x][y] = pixel;
		}
	}
	return out;
}

} // namespace deluge::ui::scenes::performance
