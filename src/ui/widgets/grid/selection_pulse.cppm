export module deluge.ui.widgets.grid.selection_pulse;
import std.compat;
import deluge.ui.gfx.color;

export namespace deluge::ui::widgets::grid {

/// @brief The grid's selected-clip pulse at @p progress: the clip's colour, dimmed (more for a red track), blended
///        toward the track's blur colour.
/// @param clip The clip's cell colour. @param track The track's hue colour. @param progress 0..65536 into the blend.
[[nodiscard]] gfx::Color selection_pulse(gfx::Color clip, gfx::Color track, int32_t progress);

} // namespace deluge::ui::widgets::grid
