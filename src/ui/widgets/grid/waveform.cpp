module deluge.ui.widgets.grid.waveform;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.frame;

namespace deluge::ui::widgets::grid {

gfx::Color waveform_col_colour(int32_t brightness, gfx::Color base) {
	const int32_t colour_value = brightness * brightness;
	return base.transform([colour_value](auto channel) {
		const int32_t value_here = (colour_value * channel) >> 16;
		// The deliberate bit-depth limiter, not rounding. See `waveform.cppm`.
		return std::clamp<int32_t>((value_here + 6) & ~15, 0, gfx::Color::kChannelMax);
	});
}

void waveform_row(GridFrame& f, int32_t y, std::span<const int32_t> brightness, gfx::Color base, bool reversed) {
	const int32_t w = f.bounds().w;

	for (int32_t x = 0; x < w; x++) {
		// The output column reads the mirrored source column when reversed.
		const int32_t source = reversed ? (w - 1 - x) : x;

		if (source < 0 || source >= static_cast<int32_t>(brightness.size())) {
			f.pad(x, y, gfx::colors::black); // If no data here
			continue;
		}
		f.pad(x, y, waveform_col_colour(brightness[source], base));
	}
}

void waveform_full(GridFrame& f, std::span<const PeakCol> cols, int32_t brightness, std::optional<gfx::Color> rgb) {
	const int32_t w = f.bounds().w;
	const int32_t rows = f.bounds().h;
	const int32_t half = rows >> 1;
	const int32_t n = std::min<int32_t>(w, static_cast<int32_t>(cols.size()));

	// Clear every row of every column before any bar is drawn, so a main column past the end of
	// the waveform ends up black -- which is also what `waveform_row` does for a column with no
	// brightness entry. The frame is the waveform's area, so a caller that wants the sidebar
	// spared passes a region rather than the root frame.
	for (int32_t y = 0; y < rows; y++) {
		for (int32_t x = 0; x < w; x++) {
			f.pad(x, y, gfx::colors::black);
		}
	}

	for (int32_t x = 0; x < n; x++) {
		if (!cols[x].valid) {
			continue;
		}
		waveform_col_bar(cols[x].min24, cols[x].max24, brightness, rgb, half,
		                 [&f, x](int32_t row, gfx::Color colour) { f.pad(x, row, colour); });
	}
}

} // namespace deluge::ui::widgets::grid
