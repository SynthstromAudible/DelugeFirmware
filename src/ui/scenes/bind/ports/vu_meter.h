#pragma once

/// @file
/// @brief The song's VU meter, which takes a song view's sidebar in place of its pads (main's
///        `View::potentiallyRenderVUMeter`): the song view, the arrangement and the performance view over either ask it
///        each frame and draw what it answers.

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief The VU meter's two levels, raw envelope levels as `widgets::grid::vu_meter` takes them.
struct VuLevels {
	float left = 0;
	float right = 0;
};

class VuMeter {
public:
	virtual ~VuMeter() = default;
	/// @brief Whether the meter takes the sidebar now: it is on, and the knobs are on level and pan, or on a clip while
	///        the meter was drawn at the last frame.
	[[nodiscard]] virtual bool shows() const = 0;
	/// @brief Whether the sidebar's pads do nothing: the meter is on and the knobs are on level and pan (the song
	///        views' `padAction` guard).
	[[nodiscard]] virtual bool takes_pads() const = 0;
	/// @brief A frame of the view the meter is over: whether it is drawn is noted, and its levels taken for the frame.
	/// @return The rows the levels light, left and right (`widgets::grid::vu_max_row`), while it shows; none when not.
	///         A frame draws the sidebar again when they move.
	virtual std::optional<std::pair<int32_t, int32_t>> sample() = 0;
	/// @brief The levels to draw: the frame's, or the levels now before a frame has taken any.
	/// @return The levels; none while the meter does not show.
	[[nodiscard]] virtual std::optional<VuLevels> levels() const = 0;
	/// @brief A root view's focus: the meter is not drawn until its next frame.
	virtual void reset() = 0;
};

} // namespace deluge::ui::scenes::bind
