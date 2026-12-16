#include "ui/widgets/grid/accidental_rows.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/rows.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::ui::widgets::grid {

namespace {

constexpr int32_t kMainCols = 16;

/// @brief Three quarters of an 8-bit channel, rounded down.
constexpr uint8_t three_quarters(uint32_t channel) {
	return static_cast<uint8_t>((channel * 3) >> 2);
}

/// @brief One hidden pitch's row painted into the main-pad columns: the colour each column takes and which it paints.
struct HiddenCells {
	std::array<RGB, kMainCols> colours{};
	std::bitset<kMainCols> touched;
};

/// @brief Paints @p notes, one hidden pitch's row, into @p w columns in the washed-out @p colour: tails first (when
///        @p tails), so a start wins the column it shares with another note's tail.
HiddenCells hidden_cells(std::span<const NoteCell> notes, bool tails, int32_t w, RGB colour) {
	HiddenCells cells;
	if (tails) {
		const RGB tail = colour.forTail();
		for (const NoteCell& note : notes) {
			if (note.len_cols == 0) {
				continue;
			}
			const int32_t first = static_cast<int32_t>(note.start_col) + 1;
			const int32_t last = static_cast<int32_t>(note.start_col) + static_cast<int32_t>(note.len_cols);
			for (int32_t x = std::max<int32_t>(first, 0); x < std::min(last, w); x++) {
				cells.colours[static_cast<size_t>(x)] = tail;
				cells.touched.set(static_cast<size_t>(x));
			}
		}
	}
	for (const NoteCell& note : notes) {
		const int32_t x = note.start_col;
		if (note.len_cols == 0 || x < 0 || x >= w) {
			continue;
		}
		const int32_t v = note.velocity;
		cells.colours[static_cast<size_t>(x)] =
		    note.starts_within ? colour.forBlur()
		                       : colour.adjustFractional(static_cast<uint16_t>((65 + v + (v >> 1)) << 8),
		                                                 static_cast<uint16_t>(255 << 8));
		cells.touched.set(static_cast<size_t>(x));
	}
	return cells;
}

} // namespace

RGB accidental_colour(RGB row_colour) {
	const uint32_t sum = static_cast<uint32_t>(row_colour.r) + row_colour.g + row_colour.b;
	const uint32_t grey = (sum * 21846) >> 16;
	return RGB{.r = three_quarters((row_colour.r + grey) >> 1),
	           .g = three_quarters((row_colour.g + grey) >> 1),
	           .b = three_quarters((row_colour.b + grey) >> 1)};
}

void accidental_row(GridFrame& f, int32_t y, const AccidentalRow& d) {
	const int32_t w = std::min({f.bounds().w, kMainCols, static_cast<int32_t>(kMaxRowCells)});
	const RGB colour = accidental_colour(d.colour);

	std::bitset<16> claimed = d.own;
	for (const std::span<const NoteCell> notes : d.rows) {
		const HiddenCells cells = hidden_cells(notes, d.tails, w, colour);
		for (int32_t x = 0; x < w; x++) {
			const auto column = static_cast<size_t>(x);
			if (cells.touched.test(column) && !claimed.test(column)) {
				(void)f.pad(x, y, cells.colours[column]);
				claimed.set(column);
			}
		}
	}
}

} // namespace deluge::ui::widgets::grid
