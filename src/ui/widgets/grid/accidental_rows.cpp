#include "ui/widgets/grid/accidental_rows.h"

#include <algorithm>

namespace deluge::ui::widgets::grid {

namespace {

constexpr int32_t kMainCols = 16;

/// @brief Three quarters of an 8-bit channel, rounded down.
constexpr uint8_t three_quarters(uint32_t channel) {
	return static_cast<uint8_t>((channel * 3) >> 2);
}

} // namespace

RGB accidental_colour(RGB row_colour) {
	const uint32_t sum = static_cast<uint32_t>(row_colour.r) + row_colour.g + row_colour.b;
	const uint32_t grey = (sum * 21846) >> 16;
	return RGB{three_quarters((row_colour.r + grey) >> 1), three_quarters((row_colour.g + grey) >> 1),
	           three_quarters((row_colour.b + grey) >> 1)};
}

void accidental_row(GridFrame& f, int32_t y, const AccidentalRow& d) {
	const int32_t w = std::min({f.bounds().w, kMainCols, static_cast<int32_t>(kMaxRowCells)});
	const RGB colour = accidental_colour(d.colour);
	const RGB tail = colour.forTail();
	const RGB blur = colour.forBlur();

	std::bitset<16> claimed = d.own;
	for (const std::span<const NoteCell> notes : d.rows) {
		RGB cells[kMainCols] = {};
		bool touched[kMainCols] = {};

		// Tails first so a start wins the column it shares with another note's tail.
		if (d.tails) {
			for (const NoteCell& note : notes) {
				if (note.len_cols == 0) {
					continue;
				}
				const int32_t first = static_cast<int32_t>(note.start_col) + 1;
				const int32_t last = static_cast<int32_t>(note.start_col) + static_cast<int32_t>(note.len_cols);
				for (int32_t x = std::max<int32_t>(first, 0); x < std::min(last, w); x++) {
					cells[x] = tail;
					touched[x] = true;
				}
			}
		}
		for (const NoteCell& note : notes) {
			const int32_t x = note.start_col;
			if (note.len_cols == 0 || x < 0 || x >= w) {
				continue;
			}
			if (note.starts_within) {
				cells[x] = blur;
			}
			else {
				const int32_t v = note.velocity;
				cells[x] = colour.adjustFractional(static_cast<uint16_t>((65 + v + (v >> 1)) << 8),
				                                   static_cast<uint16_t>(255 << 8));
			}
			touched[x] = true;
		}

		for (int32_t x = 0; x < w; x++) {
			if (touched[x] && !claimed.test(static_cast<size_t>(x))) {
				(void)f.pad(x, y, cells[x]);
				claimed.set(static_cast<size_t>(x));
			}
		}
	}
}

} // namespace deluge::ui::widgets::grid
