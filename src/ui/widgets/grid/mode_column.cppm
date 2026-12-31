export module deluge.ui.widgets.grid.mode_column;
import std.compat;
export import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::widgets::grid {

/// @brief The grid layout's mode a pad of its mode column selects.
enum class GridMode : uint8_t { Edit, Launch, Macros };

/// @brief The grid layout's mode column, as one column of the frame.
struct ModeColumn {
	GridMode active = GridMode::Edit;
	bool loop_pads = false;     ///< the community setting that adds the loop pads
	bool loop_held = false;     ///< the red loop pad is held
	bool layering_held = false; ///< the magenta loop pad is held
};

/// @brief The row each mode pad sits on.
inline constexpr int32_t kLaunchModeRow = 7;
inline constexpr int32_t kEditModeRow = 6;
inline constexpr int32_t kLoopRow = 4;
inline constexpr int32_t kLayeringRow = 3;

/// @brief Paint the mode column at column @p x: Launch green and Edit blue, full when active and dim otherwise; with
///        the loop pads, loop red and layering magenta, full while held. Every other row is black.
void mode_column(GridFrame& f, int32_t x, const ModeColumn& d);

} // namespace deluge::ui::widgets::grid
