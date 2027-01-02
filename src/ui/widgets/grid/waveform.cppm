export module deluge.ui.widgets.grid.waveform;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.widgets.core.peaks;
export import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::widgets::grid {

/// @brief Waveform-on-pads rendering.
///
/// @note Rendering only. The scan that turns a `Sample`'s clusters into per-column peaks
///       (finding peaks per column, computing brightness, computing bar positions) reads
///       `Sample`, `SampleRecorder` and the card, and stays outside this module. Everything below
///       is a pure function of its arguments.
///
/// Both entry points paint through `GridFrame::pad`, so they are region-local and the caller
/// decides which columns and rows the waveform occupies.

// ---------------------------------------------------------------------------------------------
// Single row
// ---------------------------------------------------------------------------------------------

/// @brief The largest per-column brightness this module accepts.
///
/// The value is 0..256 *inclusive*, one past what a `uint8_t` can hold, to match the source of
/// per-column brightness values exactly: clamping the span to 0..255 at the model boundary would
/// move the quantised output colour at some channel values (the colour formula's `& ~15` step
/// means a one-count difference in brightness is usually invisible but not always).
inline constexpr int32_t kWaveformMaxBrightness = 256;

/// @brief The colour to paint for one single-row column at @p brightness over base colour @p base.
///
/// Computed as:
///
///     colour_value = brightness * brightness;
///     base.transform([](channel) {
///         value_here = (colour_value * channel) >> 16;
///         return clamp((value_here + 6) & ~15, 0, kChannelMax);
///     });
///
/// @note The `& ~15` step is a deliberate bit-depth limiter, not rounding, and must not be "cleaned
///       up": it is what makes a waveform row land on a small set of shades rather than a smooth
///       gradient.
///
/// A @p brightness of 0 yields black, which is also the colour painted for a column with no data
/// -- so the two cases coincide and the caller needs no separate validity flag.
///
/// @param brightness Column brightness, in `[0, kWaveformMaxBrightness]`.
/// @param base       Base colour to scale.
/// @return The scaled, bit-depth-limited colour.
gfx::Color waveform_col_colour(int32_t brightness, gfx::Color base);

/// @brief Paint a one-row waveform across the frame's full width.
///
/// @p brightness is one value per *source* column, in `[0, kWaveformMaxBrightness]`, produced by
/// the model's peak scan. @p reversed mirrors the source index.
///
/// @note Mirroring is about the frame's own width (`f.bounds().w`), not a fixed display width, so
///       the caller must hand this component a frame exactly as wide as the waveform -- on a
///       Deluge that means opening a `region` over the main columns rather than passing a
///       sidebar-inclusive root frame, or the mirror would run across the sidebar too. Columns
///       with no entry in @p brightness are painted black.
///
/// @param f          Frame to paint into.
/// @param y          Row to paint.
/// @param brightness Per-source-column brightness values.
/// @param base       Base colour to scale each column's brightness against.
/// @param reversed   If true, column @p x reads source column `w - 1 - x` instead of `x`.
void waveform_row(GridFrame& f, int32_t y, std::span<const int32_t> brightness, gfx::Color base, bool reversed);

// ---------------------------------------------------------------------------------------------
// Full screen
// ---------------------------------------------------------------------------------------------

/// @brief `core::PeakCol`, by its grid name: one pad row is `1 << 24`.
using core::PeakCol;

/// @brief The two brightnesses a full-screen bar chooses between: coloured bars use
///        `kWaveformBarBrightnessColoured`, monochrome bars use `kWaveformBarBrightnessMono`.
///
/// Named as constants because `waveform_full` takes the brightness as an argument (the collapse
/// animation interpolates it) rather than deriving it from whether a colour is supplied.
inline constexpr int32_t kWaveformBarBrightnessColoured = 256;
inline constexpr int32_t kWaveformBarBrightnessMono = 128;

/// @brief The pads one column's vertical bar lights, from @p min24 to @p max24.
///
/// The bar is centred on a column @p half * 2 pads tall: `>> 24` floors toward minus infinity for its negative half,
/// and `y << 24` rebuilds a row's floor, so the end rows' partial coverage measures how far into the row the bar
/// reaches. Each lit pad's colour is its coverage, squared, of @p brightness over @p rgb.
///
/// @param min24      The bar's bottom, Q8.24 pads from the centre.
/// @param max24      The bar's top, Q8.24.
/// @param brightness The bar's brightness, out of 256; at most 128 when @p rgb is empty (`waveform_full`).
/// @param rgb        The bar's colour, or `nullopt` for monochrome.
/// @param half       Half the column's height, in pads.
/// @param paint      Called `paint(row, colour)` per lit pad, `row` counted from the column's bottom.
template <class Paint>
void waveform_col_bar(int32_t min24, int32_t max24, int32_t brightness, std::optional<gfx::Color> rgb, int32_t half,
                      Paint paint) {
	const int32_t y_start = std::max<int32_t>(min24 >> 24, -half);
	const int32_t y_stop = std::min<int32_t>((max24 >> 24) + 1, half);

	for (int32_t y = y_start; y < y_stop; y++) {
		int32_t colour_amount = 0; // Out of 256; every branch below assigns it

		if (y == (min24 >> 24)) {                                           // bottom row, partially covered
			const int32_t how_much_this_square = (min24 - (y << 24)) >> 16; // 8-bit
			colour_amount = brightness - ((how_much_this_square * brightness) >> 8);
		}
		else if (y < (max24 >> 24)) { // fully covered
			colour_amount = brightness;
		}
		else { // top row, partially covered
			const int32_t how_much_this_square = (max24 - (y << 24)) >> 16;
			colour_amount = ((how_much_this_square * brightness) >> 8);
		}

		const int32_t value_here = (colour_amount * colour_amount) >> 8;
		// `Color::monochrome` takes a uint8_t and the mono path relies on brightness never exceeding 128, where
		// value_here peaks at 64: `waveform_full` states that as a precondition rather than clamping it here.
		const gfx::Color color =
		    rgb.has_value() ? rgb.value().transform([value_here](auto channel) { return (value_here * channel) >> 8; })
			                : gfx::Color::monochrome(static_cast<uint8_t>(value_here));
		paint(y + half, color);
	}
}

/// @brief Paint a full-height waveform, one vertical bar per column.
///
/// Clears the whole frame first, then draws a bar for every `valid` column. A main column past the
/// end of the waveform, or one that is not `valid`, ends up black -- the same fallback
/// `waveform_row` uses for a column with no brightness entry. The frame is the waveform's area, so
/// give the component a region rather than the sidebar-inclusive root frame.
///
/// Bars are centred on the frame: `f.bounds().h >> 1`, so the component works on a frame of any
/// height.
///
/// @warning **Precondition:** pass `kWaveformBarBrightnessMono` when @p rgb is empty. The
///          monochrome path relies on `brightness` never exceeding 128, since a monochrome call
///          with brightness 256 would compute `Color::monochrome(256)`, which narrows to 0 in the
///          `uint8_t` parameter and paints black bars. This is not clamped here: the arithmetic is
///          transcribed exactly, and silently changing it would hide the caller's mistake instead
///          of surfacing it.
///
/// @note Unlike `waveform_row`, this takes no `reversed` flag: reversal is applied while choosing
///       which *source* column to read, before the peaks exist, so with the scan on the model's
///       side the caller reverses the span it passes in.
///
/// @param f          Frame to paint into.
/// @param cols       Per-column peak extents, one entry per column.
/// @param brightness Bar brightness; pass `kWaveformBarBrightnessColoured` or
///                    `kWaveformBarBrightnessMono` (see the precondition above).
/// @param rgb        Bar colour, or `nullopt` to paint monochrome bars.
void waveform_full(GridFrame& f, std::span<const PeakCol> cols, int32_t brightness, std::optional<gfx::Color> rgb);

} // namespace deluge::ui::widgets::grid
