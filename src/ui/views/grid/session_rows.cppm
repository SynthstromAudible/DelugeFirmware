export module deluge.ui.views.grid.session_rows;
import std;
import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.frame;
export import deluge.ui.views.grid.track_sidebar;

export namespace deluge::ui::views::grid {

/// @brief One clip's row in the session's rows layout.
struct SessionRow {
	std::array<gfx::Color, 16> pads{}; ///< the clip's single row, as its track draws it
	bool input_learned_flash = false;  ///< learn's on phase, the track's input learned: the row at half pink
	bool input_learning_dim = false;   ///< learn's on phase, the track's input being learned: the row at half
};

/// @brief The rows layout: each row's clip (none: dark), and the two sidebar columns.
struct SessionRows {
	std::array<std::optional<SessionRow>, 8> rows{}; ///< by row, 0 at the bottom
	TrackSidebar sidebar;
};

/// @brief Paint the rows layout.
void session_rows(widgets::grid::GridFrame& f, const SessionRows& d);

} // namespace deluge::ui::views::grid
