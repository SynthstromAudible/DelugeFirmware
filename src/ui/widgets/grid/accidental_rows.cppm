export module deluge.ui.widgets.grid.accidental_rows;
import std.compat;
import deluge.ui.gfx.color;
export import deluge.ui.widgets.grid.frame;
export import deluge.ui.widgets.grid.rows;

export namespace deluge::ui::widgets::grid {

/// @brief An out-of-scale note's colour on the in-scale row it hangs off: the row's colour averaged with its own grey
///        (the channels' mean) and taken to three quarters.
///
/// Channels are 8-bit (0..255), not a Q-format. The mean is `(sum * 21846) >> 16`, which equals `sum / 3` for every
/// channel sum 0..765, so the wash needs no division.
///
/// @param row_colour The in-scale row's colour, before the wash.
/// @return The washed colour.
[[nodiscard]] gfx::Color accidental_colour(gfx::Color row_colour);

/// @brief The hidden notes of one in-scale row: what is drawn over the row's own notes.
///
/// The hidden pitches' rows are drawn in the order given, each over the columns no earlier row and no note of the
/// in-scale row has claimed: the first to claim a column keeps it, whatever its note there (a later row's start does
/// not beat an earlier row's tail).
struct AccidentalRow {
	/// The in-scale row's colour, before the wash (8-bit channels).
	gfx::Color colour;
	/// Whether a note's tail is drawn; a note's own `NoteCell::tail` plays no part here.
	bool tails = true;
	/// One span per hidden pitch's row, in the order the rows are drawn, each windowed into columns as for
	/// `ClipRowData::notes`. Within one row a start beats a tail.
	std::span<const std::span<const NoteCell>> rows;
	/// The main-pad columns the row's own notes painted; those keep their colour.
	std::bitset<16> own;
};

/// @brief Draw the hidden notes on row @p y, washed out, over what the row's own notes drew.
///
/// Only the columns a hidden note touches and nothing earlier claimed are written; the rest of the row is left as
/// it was. Columns past the 16 main pads are never touched.
///
/// @param f The frame to paint into.
/// @param y The row, in frame coordinates.
/// @param d The hidden notes and the row's own columns.
void accidental_row(GridFrame& f, int32_t y, const AccidentalRow& d);

} // namespace deluge::ui::widgets::grid
