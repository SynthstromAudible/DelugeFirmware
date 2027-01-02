export module deluge.ui.views.grid.session_grid;
import std;
import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.grid_cell;
import deluge.ui.widgets.grid.mode_column;
import deluge.ui.widgets.grid.section_pad;

export namespace deluge::ui::views::grid {

/// @brief The grid layout: a cell per track and section on screen (none: dark), the section column (or, in the
///        macros mode, each macro's pad colour), and the mode column.
struct SessionGrid {
	std::array<std::array<std::optional<widgets::grid::GridCell>, 16>, 8>
	    cells{}; ///< [row][column], row 0 at the bottom
	std::array<std::variant<widgets::grid::SectionPad, gfx::Color>, 8> sections{}; ///< column 16, by row
	widgets::grid::ModeColumn modes;                                               ///< column 17
};

/// @brief Paint the grid layout.
void session_grid(widgets::grid::GridFrame& f, const SessionGrid& d);

} // namespace deluge::ui::views::grid
