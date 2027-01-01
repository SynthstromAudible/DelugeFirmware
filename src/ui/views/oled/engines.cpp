module deluge.ui.views.oled.engines;
import std.compat;
import deluge.ui.gfx.oled.font;
import deluge.ui.gfx.oled.geometry;
import deluge.ui.widgets.oled.cycles;
import deluge.ui.widgets.oled.fields;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.graphs;
import deluge.ui.widgets.oled.marks;
import deluge.ui.widgets.oled.objects;
import deluge.ui.widgets.oled.text;
import deluge.ui.widgets.oled.waveform;
import deluge.ui.views.oled.detail.layout;

namespace deluge::ui::views::oled {

namespace {

using widgets::oled::OledFrame;

/// @brief The title band, with its note when there is one; then the body under it.
gfx::oled::Rect titled(OledFrame& f, std::string_view title, std::string_view note) {
	if (note.empty()) {
		widgets::oled::title(f, title);
	}
	else {
		widgets::oled::title_note(f, title, note);
	}
	return detail::body_rect(f, 0);
}

} // namespace

void cycle_pair_overview(OledFrame& f, const CyclePairOverview& d) {
	const gfx::oled::Rect body = titled(f, d.title, d.note);
	widgets::oled::cycle_pair(f, body, d.top, d.bottom);
}

void cycle_overview(OledFrame& f, const CycleOverview& d) {
	const gfx::oled::Rect body = titled(f, d.title, d.note);
	widgets::oled::cycle(f, body, d.reference, {.dotted = true, .centre_line = true, .cycles = 2.f});
	widgets::oled::cycle(f, body, d.live, {.cycles = 2.f});
}

void op_grid_overview(OledFrame& f, const OpGridOverview& d) {
	const gfx::oled::Rect body = titled(f, d.title, {});
	widgets::oled::op_grid(f, body, d.grid);
}

void op_boxes_overview(OledFrame& f, const OpBoxesOverview& d) {
	const gfx::oled::Rect body = titled(f, d.title, d.note);
	widgets::oled::op_boxes(f, body, d.boxes);
}

void table_overview(OledFrame& f, const TableOverview& d) {
	const gfx::oled::Rect body = titled(f, d.title, d.note);
	widgets::oled::table_ridgeline(f, body, d.table, d.read);
}

void resonator_overview(OledFrame& f, const ResonatorOverview& d) {
	const gfx::oled::Rect body = titled(f, d.title, d.note);
	switch (d.drawing) {
	case ResonatorDrawing::String:
		widgets::oled::string_cycle(f, body, d.displacement, d.ends);
		break;
	case ResonatorDrawing::Object:
		widgets::oled::resonator_object(f, body, d.pose);
		break;
	case ResonatorDrawing::Bowed:
		widgets::oled::string_cycle(f, body, d.displacement, d.ends, d.lens);
		break;
	case ResonatorDrawing::Body:
		widgets::oled::delay_rails(f, body, d.rails);
		break;
	}
}

void sample_overview(OledFrame& f, const SampleOverview& d) {
	widgets::oled::title(f, d.title);
	const gfx::oled::Rect body = detail::body_rect(f, 0);
	widgets::oled::waveform(f, body, d.peaks);
	widgets::oled::voice_marks(f, body, d.positions);
}

void physical_overview(OledFrame& f, const PhysicalOverview& d) {
	constexpr int32_t kLabelWidth = 10;
	const gfx::oled::Rect body = titled(f, d.title, d.note);
	const auto [upper, lower] = body.split_rows(body.h / 2);
	for (const auto& [row, area, label] :
	     {std::tuple{&d.top, upper, std::string_view{"1"}}, std::tuple{&d.bottom, lower, std::string_view{"2"}}}) {
		f.glyphs(label, area.x, area.y + 1, gfx::oled::FontId::Apple7);
		const gfx::oled::Rect drawing{.x = area.x + kLabelWidth, .y = area.y, .w = area.w - kLabelWidth, .h = area.h};
		if (row->object) {
			widgets::oled::resonator_object(f, drawing, row->pose);
		}
		else {
			widgets::oled::string_cycle(f, drawing, row->displacement, {});
		}
	}
	if (d.chain) {
		// Under the first row's label, into the second's: the first resonator feeds the second
		widgets::oled::chain_arrow(f, 2, upper.y + 9, lower.y - 1);
	}
}

} // namespace deluge::ui::views::oled
