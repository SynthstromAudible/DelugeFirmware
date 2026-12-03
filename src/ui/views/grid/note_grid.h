#pragma once
#include "ui/gfx/grid/pad_grid.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/rows.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <span>

/// @file
/// @brief An instrument clip's main pads: each pad row's notes or kit row, the accidentals hidden behind an in-scale
///        row, the undefined area, the note editor's held and selected notes, and the playhead.

namespace deluge::ui::views::grid {

/// @brief One pad row of the clip, as notes or a kit row.
struct NoteGridRow {
	/// The row's own notes and colours (`ClipRowData::colour` is the row colour the accidentals and the note editor's
	/// marks derive from). A pad row with no note row behind it has no notes: it draws black.
	widgets::grid::ClipRowData row{};
	/// The hidden pitches drawn washed out on this in-scale row: one span per hidden pitch's row that has notes, in
	/// pitch order from the lowest (`widgets::grid::AccidentalRow::rows`); empty for none.
	std::span<const std::span<const widgets::grid::NoteCell>> hidden{};
	/// Whether the hidden notes draw their tails (the clip's `allowNoteTails`).
	bool hidden_tails = true;
	/// The main-pad columns with no time behind them: past the row's effective length, or a square triplets leave
	/// empty. They draw grey over anything else.
	std::bitset<16> undefined{};
};

/// @brief What the clip's main pads show this pass.
struct NoteGrid {
	/// Each pad row, by row with 0 at the bottom.
	std::array<NoteGridRow, gfx::grid::kDelugeGrid.rows> rows{};
	/// The note editor's pressed note pads, per row: each draws its row colour's blur colour.
	std::array<std::bitset<16>, gfx::grid::kDelugeGrid.rows> held{};
	/// The note editor's selected notes' squares, per row, while no note pad is pressed: each pulses.
	std::array<std::bitset<16>, gfx::grid::kDelugeGrid.rows> pulse{};
	/// The pulse's progress, 0..65536 into `widgets::grid::selection_pulse`'s blend.
	int32_t pulse_progress = 0;
	/// Each row's tick square, by row with 0 at the bottom.
	std::array<widgets::grid::TickSquare, gfx::grid::kDelugeGrid.rows> ticks{};
	/// A muted row's tick square colour (the muted-colour setting).
	RGB muted_tick{};
	/// Paint the tick squares (the flash cursor is Slow and no horizontal scroll is running).
	bool show_ticks = false;
};

/// @brief Paint the clip's main pads, columns 0..15; the sidebar is left as it was.
///
/// Per row, bottom-up: `clip_row` over the row's notes (clearing the row first), then `accidental_row` with the
/// hidden notes, which keep off every column the row's own notes painted, then the undefined area. Then over the
/// whole grid the note editor's marks: each held pad's row colour blurred (`RGB::forBlur()`), or, with nothing held,
/// each selected square's pulse (`widgets::grid::selection_pulse` of the pad as drawn so far and the row colour).
/// The tick squares go over everything, as the pad driver substitutes them as it sends the pads.
///
/// The undefined area, as the legacy clip view draws it: each row's effective length is the row's own loop length
/// when it has one, else the clip's (a pad row with no note row takes the clip's). Every column from the one after the
/// square holding the length's last tick (`getSquareFromPos(length - 1) + 1`, at least 0) to the right edge is grey
/// (`gui::colours::grey`), whatever the notes or accidentals drew there. While triplets are on and the zoom is at or
/// below the triplets level, a square whose start and end positions coincide holds no time and is grey too. The scene
/// works out those columns into `NoteGridRow::undefined`; the view paints them.
///
/// @param f The root frame: columns 0..15 are the main pads.
/// @param d What to show.
void note_grid(widgets::grid::GridFrame& f, const NoteGrid& d);

} // namespace deluge::ui::views::grid
