#include "ui/views/oled/editing.h"

#include "ui/gfx/oled/geometry.h"
#include "ui/views/oled/detail/layout.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/columns.h"
#include "ui/widgets/oled/counters.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text.h"
#include "ui/widgets/oled/timeline_strips.h"
#include "ui/widgets/oled/waveform.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace deluge::ui::views::oled {

void zoom_held(widgets::oled::OledFrame& f, const ZoomHeld& d) {
	widgets::oled::title_note(f, d.title, d.length);
	detail::big_text(f, d.zoom);
	constexpr int32_t kBar = 7;
	widgets::oled::position_bar(f, {0, f.bounds().h - kBar, f.bounds().w, kBar}, d.total, d.start, d.len);
}

void quantize_held(widgets::oled::OledFrame& f, const QuantizeHeld& d) {
	widgets::oled::title_note(f, d.title, d.amount_text);
	widgets::oled::quantize_graph(f, detail::body_rect(f, 0), d.length_ticks, d.grid_ticks, d.notes, d.amount);
}

void step_held(widgets::oled::OledFrame& f, const StepHeld& d) {
	// a view draws and never reads input: the columns go in a region granted none
	// `columns` lays its labels out at fixed rows for the 128x43 visible panel but draws its focus rule 3 rows above
	// its rect's bottom: give it that panel's height, so on a taller frame the rule stays under the labels
	const int32_t h = std::min(f.bounds().h, gfx::oled::kDelugeOled.visible_height());
	f.region({0, 0, f.bounds().w, h}, false, [&](widgets::oled::OledFrame& g) {
		widgets::core::ColumnsState state{};
		widgets::oled::columns(g, g.bounds(), state, d.columns, d.title);
	});
}

void automation_lane_moment(widgets::oled::OledFrame& f, const AutomationLaneMoment& d) {
	widgets::oled::title_note(f, d.param, d.note);
	widgets::oled::automation_lane(f, detail::body_rect(f, 0), d.length_ticks, d.nodes, d.empty_value, d.window_start,
	                               d.window_len, d.playhead);
}

void slicer(widgets::oled::OledFrame& f, const Slicer& d) {
	widgets::oled::title_note(f, d.title, d.count);
	const int32_t top = detail::row_y(f, 0);
	const int32_t last = detail::last_row_y(f);
	widgets::oled::sliced_waveform(f, {0, top, f.bounds().w, std::max(0, last - 1 - top)}, d.peaks, d.slice_cols,
	                               d.focused);
	detail::text_pair(f, last, {d.start, d.length});
}

void moving_kit_row(widgets::oled::OledFrame& f, const ListMoment& d) {
	widgets::oled::title_note(f, d.title, d.note);
	detail::list_rows(f, d.rows, d.current);
}

void randomized_drums(widgets::oled::OledFrame& f, const ListMoment& d) {
	widgets::oled::title_note(f, d.title, d.note);
	detail::list_rows(f, d.rows, d.current);
}

void undo(widgets::oled::OledFrame& f, const Undo& d) {
	widgets::oled::title_note(f, d.title, d.left);
	const std::array<RowText, 3> rows{{{d.what, {}}, {d.where, {}}, {d.redo_label, d.redo_hint}}};
	detail::text_rows(f, rows);
}

} // namespace deluge::ui::views::oled
