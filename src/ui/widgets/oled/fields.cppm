export module deluge.ui.widgets.oled.fields;
import std.compat;
export import deluge.ui.widgets.oled.frame;
import deluge.ui.gfx.oled.geometry;

/// @file
/// @brief The fields family: a two-dimensional table drawn as a surface. `table_ridgeline` stacks a wavetable's
///        frames back to front, each hiding what is behind it, and draws where the oscillator reads on top. Pure
///        layout: the frames come from a cache the loader fills, the read from an engine's drawing function.

export namespace deluge::ui::widgets::oled {

/// @brief A table's frames, frame-major: frame k's sample i is `samples[k * frame_len + i]`, -1..1 (clamped).
struct TableFrames {
	std::span<const float> samples; ///< `frame_count * frame_len` values; fewer draws only the frames they fill.
	uint8_t frame_count;            ///< Frames, back (first) to front (last).
	uint8_t frame_len;              ///< Samples in each frame, one cycle.
};

/// @brief One point the oscillator reads: where in the table, and what it reads there.
struct ReadPoint {
	float x;     ///< 0..1 across the cycle (clamped).
	float frame; ///< 0..1 from the back frame to the front (clamped).
	float value; ///< -1..1, what it reads (clamped).
};

/// @brief A table as a ridgeline, with its read path drawn on it.
///
/// The frames stack from the back (the body's top) to the front (its bottom row), each dotted, tapered by `sin(πx)`
/// at both ends, and cleared beneath so a nearer frame hides what is behind it. Then @p read is drawn solid on top,
/// each point at its frame's depth and its value's height: a flat read is points at one frame; the rotating
/// wavetable's is a path tilted through the stack. Consecutive points more than 8 columns apart (a wrap, a fold) are
/// not joined; a point with a NaN is left out.
/// @param f    the frame to draw into
/// @param body the area, frame-local
/// @param t    the table
/// @param read the read path, in phase order; empty draws the table alone
void table_ridgeline(OledFrame& f, gfx::oled::Rect body, const TableFrames& t, std::span<const ReadPoint> read);

} // namespace deluge::ui::widgets::oled
