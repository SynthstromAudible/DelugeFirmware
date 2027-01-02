export module deluge.ui.views.grid.performance;
import std;
import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.frame;

/// @file
/// @brief The performance view's main pads: each of the sixteen FX columns' eight pads in the colour the scene's
///        present step chose (the column's colour or tail, the lit row, the param editor's shortcuts).

export namespace deluge::ui::views::grid {

/// @brief Every main pad's colour, `[column][row]`, row 0 at the bottom.
struct PerformancePads {
	std::array<std::array<gfx::Color, 8>, 16> colour{};
};

/// @brief Paint the main pads as @p d gives them.
void performance_pads(widgets::grid::GridFrame& main, const PerformancePads& d);

} // namespace deluge::ui::views::grid
