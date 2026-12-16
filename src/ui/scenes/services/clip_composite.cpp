#include "ui/scenes/services/clip_composite.h"
#include "project/clip_address.h"
#include "project/note_probability.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/views/grid/row_composite.h"
#include "ui/widgets/grid/rows.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::services {

namespace {

namespace grid = widgets::grid;

grid::NoteFill fill_of(project::FillMode fill) {
	switch (fill) {
	case project::FillMode::FILL:
		return grid::NoteFill::Fill;
	case project::FillMode::NOT_FILL:
		return grid::NoteFill::NotFill;
	default:
		return grid::NoteFill::Off;
	}
}

} // namespace

std::span<const grid::NoteCell> note_cells(const bind::RowCells& from, bool tails, NoteCells& out) {
	size_t n = 0;
	for (size_t i = 0; i < from.size() && n < out.size(); ++i) {
		const bind::RowCell& c = from[i];
		out[n++] = {.start_col = c.start_col,
		            .len_cols = c.len_cols,
		            .velocity = c.velocity,
		            .starts_within = c.starts_within,
		            .tail = tails,
		            .fill = fill_of(c.fill),
		            .non_default_params = c.non_default};
	}
	return {out.data(), n};
}

views::grid::RowComposite clip_composite(const bind::ClipRowFacts& facts, project::ClipAddress clip, bind::RowSpan span,
                                         const timeline::TimelineState& at, bool fill_mode) {
	views::grid::RowComposite out;
	NoteCells cells{};
	const bind::SquareEdges edges = at.square_edges();
	const bind::RowIndices rows = facts.clip_rows(clip, span);
	for (int32_t i = rows.first; i < rows.end; ++i) {
		const std::optional<bind::RowCellsFact> row = facts.clip_row_cells(clip, i, edges);
		if (!row) {
			continue;
		}
		const RGB colour{.r = row->colour.r, .g = row->colour.g, .b = row->colour.b};
		out.add(grid::ClipRowData{
		    .colour = colour,
		    .tail_colour = colour.forTail(),
		    .blur_colour = colour.forBlur(),
		    .notes = note_cells(row->cells, row->tails, cells),
		    .overwrite_existing = false,
		    .fill_mode_active = fill_mode,
		});
	}
	return out;
}

} // namespace deluge::ui::scenes::services
