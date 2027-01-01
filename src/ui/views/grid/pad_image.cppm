export module deluge.ui.views.grid.pad_image;
import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.widgets.grid.frame;

/// @file
/// @brief A snapshot of the main pads, painted back as it was taken.

export namespace deluge::ui::views::grid {

/// @brief What the 16x8 main pads showed, pad for pad: `pads[y][x]`.
struct PadImage {
	gfx::Color pads[gfx::grid::kDelugeGrid.rows][gfx::grid::kDelugeGrid.main_cols]; ///< Each main pad's colour.
};

/// @brief Paint @p d over @p f's main pads: every pad both @p d and @p f's bounds cover, so a root frame keeps its
///        sidebar.
/// @param f The frame: the root frame, or a region over the main pads.
/// @param d The pads to show.
void pads(widgets::grid::GridFrame& f, const PadImage& d);

/// @brief Paint @p g over @p f: every pad both cover, sidebar included -- a whole-grid image, such as a song's
///        preview.
/// @param f The frame.
/// @param g The pads to show.
void grid_image(widgets::grid::GridFrame& f, const gfx::grid::PadGrid& g);

} // namespace deluge::ui::views::grid
