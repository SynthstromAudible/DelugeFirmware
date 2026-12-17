#include "ui/views/grid/note_grid.h"

#include "ui/gfx/grid/pad_grid.h"
#include "ui/gfx/grid/palette.h"
#include "ui/widgets/grid/accidental_rows.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/rows.h"
#include "ui/widgets/grid/selection_pulse.h"

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>

namespace deluge::ui::views::grid {

namespace {

constexpr int32_t kMainCols = gfx::grid::kDelugeGrid.main_cols;
constexpr int32_t kRows = gfx::grid::kDelugeGrid.rows;

/// @brief The main-pad columns the row's own notes paint: each start on the pads, and its tail where it has one.
std::bitset<16> own_columns(const widgets::grid::ClipRowData& row) {
	std::bitset<16> own;
	for (const widgets::grid::NoteCell& note : row.notes) {
		if (note.len_cols == 0) {
			continue;
		}
		const int32_t first = note.start_col;
		const int32_t last = note.tail ? first + note.len_cols : first + 1;
		for (int32_t x = std::max(first, int32_t{0}); x < std::min(last, kMainCols); x++) {
			own.set(static_cast<size_t>(x));
		}
	}
	return own;
}

/// @brief Each pad row's own notes, the hidden pitches washed out over it, and grey where no time is.
void paint_rows(widgets::grid::GridFrame& main, const NoteGrid& d) {
	for (int32_t y = 0; y < kRows; y++) {
		const NoteGridRow& r = d.rows[y];
		(void)widgets::grid::clip_row(main, y, r.row);
		if (!r.hidden.empty()) {
			widgets::grid::accidental_row(
			    main, y,
			    {.colour = r.row.colour, .tails = r.hidden_tails, .rows = r.hidden, .own = own_columns(r.row)});
		}
		for (int32_t x = 0; x < kMainCols; x++) {
			if (r.undefined.test(static_cast<size_t>(x))) {
				(void)main.pad(x, y, gui::colours::grey);
			}
		}
	}
}

/// @brief The held squares in their rows' blur colour, or, none held, the selection's pulse.
void paint_marks(widgets::grid::GridFrame& main, const NoteGrid& d) {
	const bool any_held = std::ranges::any_of(d.held, [](const std::bitset<16>& cols) { return cols.any(); });
	for (int32_t y = 0; y < kRows; y++) {
		const RGB colour = d.rows[y].row.colour;
		const std::bitset<16>& marks = any_held ? d.held[y] : d.pulse[y];
		for (int32_t x = 0; x < kMainCols; x++) {
			if (!marks.test(static_cast<size_t>(x))) {
				continue;
			}
			(void)main.pad(x, y,
			               any_held ? colour.forBlur()
			                        : widgets::grid::selection_pulse(main.peek(x, y), colour, d.pulse_progress));
		}
	}
}

} // namespace

void note_grid(widgets::grid::GridFrame& f, const NoteGrid& d) {
	f.region({.x = 0, .y = 0, .w = kMainCols, .h = kRows}, [&](widgets::grid::GridFrame& main) {
		paint_rows(main, d);
		paint_marks(main, d);
		if (d.show_ticks) {
			widgets::grid::tick_squares(main, d.ticks, d.muted_tick);
		}
	});
}

} // namespace deluge::ui::views::grid
