module;
/// @file
/// @brief A vertical scroll sliding the whole pad grid one row at a time from what it showed to the new view: legacy's
///        `UI_MODE_VERTICAL_SCROLL`, as `PadLEDs::vertical::renderScroll` (`origin/main:src/deluge/hid/led/pad_leds.h`)
/// draws it (the song browser's way in and out).

export module deluge.ui.widgets.grid.vertical_transition;
import std.compat;
import deluge.ui.gfx.grid.pad_grid;
export import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::widgets::grid {

/// @brief How often a running vertical scroll moves one more row, in ms: the song browser's timer,
///        `UI_MS_PER_REFRESH_SCROLLING * 4`.
inline constexpr uint32_t kVerticalScrollStepMs = 28;

/// @brief A vertical scroll sliding between two frames of the same rows, sidebar included.
///
/// The owner starts it with `begin_vertical` from what it showed and paints the new view into the `to` it answers;
/// each render then hands its frame to `vertical_transition`, which paints the step and answers whether the scroll
/// is still running. While it runs the owner paints nothing of its own.
struct VerticalTransition {
	bool active = false;                    ///< whether it is still sliding
	std::optional<gfx::grid::PadGrid> from; ///< what the pads showed when it began
	std::optional<gfx::grid::PadGrid> to;   ///< the view it brings in
	int8_t direction = 1;                   ///< +1: the view goes down and the new one comes in from the top; -1 up
	uint8_t rows = 0;                       ///< how many rows slide
	uint32_t start_ms = 0;                  ///< when it began
};

/// @brief Start a vertical scroll from @p from at @p now_ms
///        (`PadLEDs::vertical::setupScroll` (`origin/main:src/deluge/hid/led/pad_leds.h`)).
/// @param s The transition to (re)start; a running one is replaced.
/// @param from What the pads showed.
/// @param direction +1: the view slides down, the new one in from the top; -1: up, the new one in from the bottom.
/// @param now_ms The clock now.
/// @return The scroll's `to`: black at `from`'s dimensions, for the caller to paint the new view into (or leave black
///         to scroll into nothing).
gfx::grid::PadGrid& begin_vertical(VerticalTransition& s, const gfx::grid::PadGrid& from, int8_t direction,
                                   uint32_t now_ms);

/// @brief Paint the running scroll's step for @p f's clock, as `renderScroll` does: the first row at once, one more
///        every `kVerticalScrollStepMs`, until every row has come in.
/// @return True while the scroll runs (this frame painted one of its steps); false once it has ended.
bool vertical_transition(GridFrame& f, VerticalTransition& s);

} // namespace deluge::ui::widgets::grid
