#include "ui/views/grid/session_grid.h"

#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/grid_cell.h"
#include "ui/widgets/grid/mode_column.h"
#include "ui/widgets/grid/section_pad.h"
import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

namespace deluge::ui::views::grid {

void session_grid(widgets::grid::GridFrame& f, const SessionGrid& d) {
	for (int32_t y = 0; y < 8; ++y) {
		for (int32_t x = 0; x < 16; ++x) {
			const auto& cell = d.cells[y][x];
			(void)f.pad(x, y, cell ? widgets::grid::grid_cell_colour(*cell) : gfx::colors::black);
		}
		const auto& section = d.sections[y];
		if (const auto* pad = std::get_if<widgets::grid::SectionPad>(&section)) {
			widgets::grid::section_pad(f, 16, y, *pad);
		}
		else {
			(void)f.pad(16, y, std::get<gfx::Color>(section));
		}
	}
	widgets::grid::mode_column(f, 17, d.modes);
}

} // namespace deluge::ui::views::grid
