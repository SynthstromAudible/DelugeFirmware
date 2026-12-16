#include "ui/widgets/grid/rows.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/grid/frame.h"

#include <algorithm>
#include <cstdint>
#include <span>

namespace deluge::ui::widgets::grid {

namespace {

/// Fold one pad's answer into a row's: the pressed column travels in `Response::index` (-1 = no
/// press) and its velocity in `Response::velocity`, with the leftmost press winning when a tick
/// brings more than one.
void accumulate(core::Response& out, const core::Response& pad, int32_t x) {
	out.released = out.released || pad.released;
	out.held = out.held || pad.held;
	if (pad.pressed && !out.pressed) {
		out.pressed = true;
		out.index = static_cast<int16_t>(x);
		out.velocity = pad.velocity;
	}
}

/// The fill-mode / note-editor recolouring, called only from the exact-start arm below.
///
/// Legacy runs this after every square, but its outer test is "the pixel is neither the row's blur
/// colour nor its tail colour" and both inner arms need `drewNote`, so the only pixel it can ever
/// change is the one the exact-start arm just wrote. Legacy's colour comparison is kept here: a
/// start colour that happens to equal the blur or tail colour is left alone, exactly as legacy
/// leaves it (`InstrumentClip::renderAsSingleRow` really does pass `blurColour == mainColour` when
/// `allowBlur` is false).
RGB recoloured(RGB pixel, const NoteCell& note, const ClipRowData& data) {
	if (pixel == data.blur_colour || pixel == data.tail_colour) {
		return pixel;
	}
	if (data.fill_mode_active) {
		if (note.fill == NoteFill::Fill) {
			return data.blue;
		}
		if (note.fill == NoteFill::NotFill) {
			return data.red;
		}
		// Legacy's arms are `if (fill mode) ... else if (note editor) ...`, so an ordinary note
		// while fill mode is active is never given the note editor's colour.
		return pixel;
	}
	if (data.note_editor && note.non_default_params) {
		return data.yellow;
	}
	return pixel;
}

} // namespace

core::Response row(GridFrame& f, int32_t y, std::span<const RGB> cells) {
	const int32_t w = std::min({f.bounds().w, static_cast<int32_t>(cells.size()), static_cast<int32_t>(kMaxRowCells)});

	core::Response out;
	for (int32_t x = 0; x < w; x++) {
		accumulate(out, f.pad(x, y, cells[x]), x);
	}
	return out;
}

ClipRowCells clip_row_cells(const ClipRowData& data, int32_t width) {
	const int32_t w = std::clamp<int32_t>(width, 0, kMaxRowCells);

	// Every column starts black and unpainted, and a row with no notes stays that way (legacy's early empty-notes
	// return).
	ClipRowCells out;

	// Pass 1 -- continuing notes. A note contributes tail columns only when `allowNoteTails` is
	// set for it, which is legacy's `noteEnd > squareStartPos && allowNoteTails`. A note that began
	// left of the window (negative `start_col`, whether scrolled off or wrapped around the loop)
	// contributes nothing else, and the clamp to 0 below is what makes its visible columns start
	// at the left edge.
	for (const NoteCell& note : data.notes) {
		if (!note.tail || note.len_cols == 0) {
			continue;
		}
		const int32_t first = static_cast<int32_t>(note.start_col) + 1; // the start column is a start, not a tail
		const int32_t last = static_cast<int32_t>(note.start_col) + static_cast<int32_t>(note.len_cols); // exclusive
		for (int32_t x = std::max<int32_t>(first, 0); x < std::min(last, w); x++) {
			out.colours[x] = data.tail_colour;
			out.painted.set(x);
		}
	}

	// Pass 2 -- note starts, after the tails so a start always wins the column it shares with
	// another note's tail (legacy's per-square if/else-if reaches the "starts within" / "starts
	// on" arms before the continuing-note arm).
	for (const NoteCell& note : data.notes) {
		if (note.len_cols == 0) {
			continue;
		}
		const int32_t x = static_cast<int32_t>(note.start_col);
		if (x < 0 || x >= w) {
			continue; // began before the window (or past it): only its tail is visible
		}
		if (note.starts_within) {
			out.colours[x] = data.blur_colour;
		}
		else {
			// "colour * (0.25 + 0.75 * velocity) but in fixed point, i.e. it'll go linearly from
			// 0.25 to max brightness with velocity" -- legacy's own description of this formula.
			// The cast to the parameter's uint16_t is legacy's own implicit narrowing -- for the
			// 0..127 velocities a Deluge produces, (65 + v + v/2) << 8 tops out at 255 << 8 and
			// fits.
			const auto numerator = static_cast<uint16_t>((65 + note.velocity + (note.velocity / 2)) << 8);
			out.colours[x] =
			    recoloured(data.colour.adjustFractional(numerator, static_cast<uint16_t>(255 << 8)), note, data);
		}
		out.painted.set(x);
	}

	// The playhead last, over whatever the notes left: legacy substitutes the flash colour for the
	// square's own colour in the driver, after the view has rendered.
	if (data.playhead_col >= 0 && data.playhead_col < w) {
		out.colours[data.playhead_col] = kPlayheadColour;
		out.painted.set(data.playhead_col);
	}
	return out;
}

core::Response clip_row(GridFrame& f, int32_t y, const ClipRowData& data) {
	const int32_t w = std::min(f.bounds().w, static_cast<int32_t>(kMaxRowCells));
	const ClipRowCells cells = clip_row_cells(data, w);
	core::Response out;
	for (int32_t x = 0; x < w; x++) {
		if (!data.overwrite_existing && !cells.painted.test(x)) {
			continue; // composited row: this column belongs to some other note row
		}
		accumulate(out, f.pad(x, y, cells.colours[x]), x);
	}
	return out;
}

} // namespace deluge::ui::widgets::grid
