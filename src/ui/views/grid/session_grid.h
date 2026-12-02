#pragma once
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/grid_cell.h"
#include "ui/widgets/grid/mode_column.h"
#include "ui/widgets/grid/section_pad.h"

#include <array>
#include <cstdint>
#include <optional>
#include <variant>

namespace deluge::ui::views::grid {

/// @brief The grid layout: a cell per track and section on screen (none: dark), the section column (or, in the
///        macros mode, each macro's pad colour), and the mode column.
struct SessionGrid {
	std::array<std::array<std::optional<widgets::grid::GridCell>, 16>, 8>
	    cells{};                                                            ///< [row][column], row 0 at the bottom
	std::array<std::variant<widgets::grid::SectionPad, RGB>, 8> sections{}; ///< column 16, by row
	widgets::grid::ModeColumn modes;                                        ///< column 17
};

/// @brief Paint the grid layout.
void session_grid(widgets::grid::GridFrame& f, const SessionGrid& d);

} // namespace deluge::ui::views::grid
