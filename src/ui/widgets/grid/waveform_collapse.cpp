module deluge.ui.widgets.grid.waveform_collapse;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.waveform;

namespace deluge::ui::widgets::grid {

namespace {

constexpr int32_t kMain = 16;
constexpr int32_t kRows = 8;
constexpr int32_t kHalf = kRows >> 1;

/// @brief One output column's bar part way from the clip's session row (progress 0) to @p bar (65536).
void draw_moving_bar(const WaveformTransition& w, int32_t x, int32_t min24, int32_t max24, int32_t brightness,
                     int32_t progress, gfx::grid::PadGrid& out) {
	// At progress 0 the bar is the session row, one pad tall at full brightness.
	const int32_t min_start = (w.to_row - kHalf) << 24;
	const int32_t max_start = (w.to_row - kHalf + 1) << 24;
	const int32_t min_now =
	    min_start + static_cast<int32_t>((static_cast<int64_t>(min24 - min_start) * progress) >> 16);
	const int32_t max_now =
	    max_start + static_cast<int32_t>((static_cast<int64_t>(max24 - max_start) * progress) >> 16);
	const int32_t brightness_now = brightness + (((256 - brightness) * progress) >> 16);
	waveform_col_bar(min_now, max_now, brightness_now, w.colour, kHalf, [&out, x](int32_t row, gfx::Color colour) {
		out.at(static_cast<uint8_t>(x), static_cast<uint8_t>(row)) = colour;
	});
}

/// @brief The waveform column output column @p x draws, reversal applied.
int32_t data_column(const WaveformTransition& w, int32_t x) {
	return w.reversed ? kMain - 1 - x : x;
}

} // namespace

void waveform_collapse(const WaveformTransition& w, int32_t progress, gfx::grid::PadGrid& out) {
	out.clear();
	const int32_t x_end = std::min(kMain, w.grey_start);
	for (int32_t x = 0; x < x_end; x++) {
		const WaveformBar& bar = w.columns[data_column(w, x)];
		if (!bar.valid) {
			continue;
		}
		const int32_t brightness = bar.brightness;
		draw_moving_bar(w, x, bar.min24, bar.max24, brightness, progress, out);
	}
	if (x_end >= kMain) {
		return;
	}
	// Past the clip's end: grey over the rows the collapse still covers.
	const int32_t grey_top = std::min(kRows, w.to_row + 1 + (((kRows - w.to_row) * progress + 32768) >> 16));
	const int32_t grey_bottom = std::max(0, w.to_row - ((w.to_row * progress + 32768) >> 16));
	for (int32_t y = grey_bottom; y < grey_top; y++) {
		for (int32_t x = std::max(0, x_end); x < kMain; x++) {
			out.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y)) = gfx::colors::grey;
		}
	}
}

void waveform_explode(const WaveformTransition& w, int32_t explodedness, int32_t x_start_big, int32_t width_ratio,
                      gfx::grid::PadGrid& out) {
	out.clear();
	const auto start_now = static_cast<int32_t>((static_cast<int64_t>(x_start_big) * (65536 - explodedness)) >> 16);

	// Output column x covers the waveform columns between its left and right edges' places in the clip's view.
	int32_t source_right = 0;
	for (int32_t dest_right = 0; dest_right <= kMain; dest_right++) {
		const int32_t source_left = source_right;
		const int32_t relative = (dest_right << 16) - start_now;
		source_right = static_cast<int32_t>((static_cast<int64_t>(relative) * width_ratio) >> 16) >> 16;
		if (dest_right == 0 || source_right <= 0) {
			continue;
		}
		const int32_t left = std::max(source_left, 0);
		const int32_t right = std::min(source_right, kMain - 1);
		if (left > right) {
			continue;
		}

		// The loudest of the columns covered; one the waveform has not read leaves the column dark.
		int32_t left_data = left;
		int32_t right_data = right;
		if (w.reversed) {
			left_data = kMain - 1 - right;
			right_data = kMain - 1 - left;
		}
		int32_t min24 = std::numeric_limits<int32_t>::max();
		int32_t max24 = std::numeric_limits<int32_t>::min();
		int32_t brightness = 0;
		bool readable = true;
		for (int32_t column = left_data; column <= right_data; column++) {
			const WaveformBar& bar = w.columns[column];
			if (!bar.valid) {
				readable = false;
				break;
			}
			min24 = std::min(min24, bar.min24);
			max24 = std::max(max24, bar.max24);
			brightness = std::max(brightness, bar.brightness);
		}
		if (readable) {
			draw_moving_bar(w, dest_right - 1, min24, max24, brightness, explodedness, out);
		}
		if (source_right >= kMain) {
			break;
		}
	}
}

} // namespace deluge::ui::widgets::grid
