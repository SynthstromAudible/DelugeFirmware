export module deluge.ui.widgets.grid.launch_countdown;
import std.compat;

export namespace deluge::ui::widgets::grid {

/// @brief The top row's column the launch countdown's playhead lights: the last sixteen sixteenth notes before a
///        launch count down the row from its left, none earlier, later or with the community setting off.
/// @param sixteenths_remaining Sixteenth notes until the launch.
/// @param enabled The launch-event playhead setting.
[[nodiscard]] std::optional<uint8_t> launch_countdown_column(int32_t sixteenths_remaining, bool enabled);

} // namespace deluge::ui::widgets::grid
