#include "ui/views/grid/row_composite.h"

#include "ui/gfx/grid/palette.h"
#include "ui/widgets/grid/rows.h"
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>

namespace deluge::ui::views::grid {

void RowComposite::add(const widgets::grid::ClipRowData& row) {
	const widgets::grid::ClipRowCells cells = widgets::grid::clip_row_cells(row, kCompositeColumns);
	for (size_t x = 0; x < kCompositeColumns; ++x) {
		if (cells.painted.test(x)) {
			pads_[x] = cells.colours[x];
			painted_.set(x);
		}
	}
}

void RowComposite::grey(std::bitset<kCompositeColumns> columns) {
	for (size_t x = 0; x < kCompositeColumns; ++x) {
		if (columns.test(x)) {
			pads_[x] = gui::colours::grey;
		}
	}
	painted_ |= columns;
}

std::array<uint8_t, kCompositeColumns> RowComposite::occupancy() const {
	std::array<uint8_t, kCompositeColumns> out{};
	for (size_t x = 0; x < kCompositeColumns; ++x) {
		out[x] = painted_.test(x) ? kOccupied : 0;
	}
	return out;
}

} // namespace deluge::ui::views::grid
