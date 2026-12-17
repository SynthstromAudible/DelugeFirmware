#include "ui/widgets/grid/instance_row.h"

#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/grid/frame.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace deluge::ui::widgets::grid {

RGB instance_cell(const InstanceSpan& span, int32_t x) {
	if (x == span.head) {
		return span.colour;
	}
	const bool loop_start = span.loop_starts[static_cast<size_t>(x)];
	switch (span.fill) {
	case InstanceFill::Session:
		return loop_start ? span.colour.dim(3) : span.colour.forBlur().dim(3);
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
void overlay(std::array<RGB, kInstanceRowColumns>& cells, const DraggedSpan& d) {
	const int32_t head = std::max(d.head, 0);
	const int32_t end = std::min(d.end, kInstanceRowColumns);
	if (!d.lit) {
		for (int32_t x = head; x < end; x++) {
			cells[static_cast<size_t>(x)] = gui::colours::black;
		}
		return;
	}
	if (head >= kInstanceRowColumns) {
		return;
	}
	const RGB tail = d.colour.forTail();
	for (int32_t x = head + 2; x < end; x++) {
		cells[static_cast<size_t>(x)] = tail;
	}
	cells[static_cast<size_t>(head)] = d.on_square ? d.colour : d.colour.forBlur();
}

} // namespace

void instance_row(GridFrame& f, int32_t y, const InstanceRow& d) {
	std::array<RGB, kInstanceRowColumns> cells{};
	cells.fill(gui::colours::black);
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
