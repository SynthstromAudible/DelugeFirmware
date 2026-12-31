module;
/// @file
/// @brief An audio clip's waveform collapsing into (or expanding out of) its session row, and exploding out of (or
///        imploding into) its arranger or grid pad.

export module deluge.ui.widgets.grid.waveform_collapse;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.pad_grid;

export namespace deluge::ui::widgets::grid {

/// @brief One waveform column's bar, as the clip view draws it: its ends and its brightness when one row tall.
struct WaveformBar {
	int32_t min24 = 0;      ///< the bar's bottom, Q8.24 pads from the screen's centre
	int32_t max24 = 0;      ///< the bar's top, Q8.24
	int32_t brightness = 0; ///< its brightness collapsed to one row, out of 256
	bool valid = false;     ///< the column was read; an invalid one draws nothing
};

/// @brief The waveform a clip transition moves.
struct WaveformTransition {
	/// The clip view's columns, as the waveform holds them: unreversed.
	std::array<WaveformBar, 16> columns{};
	gfx::Color colour{};
	/// The sample plays reversed: column x draws the waveform's column 15 - x.
	bool reversed = false;
	/// The clip's session row, which the bars collapse onto; may be off the screen.
	int32_t to_row = 0;
	/// The first main column past the clip's end: those from it grey out over the rows the collapse still covers.
	int32_t grey_start = 16;
};

/// @brief The waveform collapsing onto its session row, or expanding out of it.
/// @param w        The waveform.
/// @param progress Q16 expandedness, 0..65536: 65536 the clip's view, 0 its session row.
/// @param out      A Deluge-shaped grid; starts black.
void waveform_collapse(const WaveformTransition& w, int32_t progress, gfx::grid::PadGrid& out);

/// @brief The waveform exploding out of its pad (or imploding into it): each column of the screen takes the
///        loudest of the waveform columns it covers, and every bar collapses toward the pad's row.
/// @param w            The waveform.
/// @param explodedness Q16, 0..65536: 0 the pad, 65536 the clip's view.
/// @param x_start_big  Q16.16: the pad's column.
/// @param width_ratio  Q16: the clip view's width over the width @p explodedness shows,
///                     `(uint64_t{16 << 16} << 16) / waveform_explode_width(explodedness, x_width_big)`; the caller
///                     divides, once a frame, so the widget does not.
/// @param out          A Deluge-shaped grid; starts black.
void waveform_explode(const WaveformTransition& w, int32_t explodedness, int32_t x_start_big, int32_t width_ratio,
                      gfx::grid::PadGrid& out);

/// @brief The width @p explodedness's frame shows, Q16.16 columns: `waveform_explode`'s `width_now`, the divisor of
///        its @p width_ratio.
/// @param explodedness Q16, 0..65536.
/// @param x_width_big  Q16.16: how many columns the pad spans.
[[nodiscard]] constexpr int32_t waveform_explode_width(int32_t explodedness, int32_t x_width_big) {
	constexpr int32_t kExploded = 16 << 16;
	return x_width_big + static_cast<int32_t>((static_cast<int64_t>(kExploded - x_width_big) * explodedness) >> 16);
}

} // namespace deluge::ui::widgets::grid
