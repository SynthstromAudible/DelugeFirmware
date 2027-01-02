export module deluge.ui.views.grid.arrangement;
import std.compat;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.instance_row;
export import deluge.ui.views.grid.track_sidebar;

export namespace deluge::ui::views::grid {

/// @brief The arranger's pads: eight instance rows bottom up, the negative time a drag has scrolled into, and the
///        track sidebar (status and audition columns).
struct Arrangement {
	std::array<widgets::grid::InstanceRow, 8> rows{};
	int32_t negative_columns = 0; ///< the leftmost columns showing time before 0 (a drag to the start): grey
	TrackSidebar sidebar{};
};

/// @brief Paint the main pads and the sidebar of @p f. The negative columns are grey on every row, over whatever an
///        instance row painted there.
void arrangement(widgets::grid::GridFrame& f, const Arrangement& d);

/// @brief Paint the main pads of @p f alone: the instance rows and the negative columns (`arrangement` without the
///        sidebar).
void arrangement_main(widgets::grid::GridFrame& f, const Arrangement& d);

} // namespace deluge::ui::views::grid
