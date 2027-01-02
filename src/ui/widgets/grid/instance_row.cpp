module deluge.ui.widgets.grid.instance_row;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.frame;

namespace deluge::ui::widgets::grid {

gfx::Color instance_cell(const InstanceSpan& span, int32_t x) {
	if (x == span.head) {
		return span.colour;
	}
	const bool loop_start = span.loop_starts[static_cast<size_t>(x)];
	switch (span.fill) {
	case InstanceFill::Session:
		return loop_start ? span.colour.dim(3) : span.colour.for_blur().dim(3);
	case InstanceFill::ArrangementOnly:
		return loop_start ? span.colour.dim(2) : span.colour.dim(4);
	case InstanceFill::Empty:
		break;
	}
	return span.colour.dim(4);
}

namespace {

/// The dragged span over @p cells: lit, its head, the square after it keeping the row's colour, the rest up to its end
/// in the tail shade; dark, black. Columns are clamped to the row.
void overlay(std::array<gfx::Color, kInstanceRowColumns>& cells, const DraggedSpan& d) {
	const int32_t head = std::max(d.head, 0);
	const int32_t end = std::min(d.end, kInstanceRowColumns);
	if (!d.lit) {
		for (int32_t x = head; x < end; x++) {
			cells[static_cast<size_t>(x)] = gfx::colors::black;
		}
		return;
	}
	if (head >= kInstanceRowColumns) {
		return;
	}
	const gfx::Color tail = d.colour.for_tail();
	for (int32_t x = head + 2; x < end; x++) {
		cells[static_cast<size_t>(x)] = tail;
	}
	cells[static_cast<size_t>(head)] = d.on_square ? d.colour : d.colour.for_blur();
}

} // namespace

void instance_row(GridFrame& f, int32_t y, const InstanceRow& d) {
	std::array<gfx::Color, kInstanceRowColumns> cells{};
	cells.fill(gfx::colors::black);
	for (const InstanceSpan& s : d.spans) {
		for (int32_t x = std::max(s.head, 0); x < std::min(s.end, kInstanceRowColumns); x++) {
			cells[static_cast<size_t>(x)] = instance_cell(s, x);
		}
	}
	if (d.dragged) {
		overlay(cells, *d.dragged);
	}
	for (int32_t x = 0; x < kInstanceRowColumns; x++) {
		(void)f.pad(x, y, cells[static_cast<size_t>(x)]);
	}
}

} // namespace deluge::ui::widgets::grid
