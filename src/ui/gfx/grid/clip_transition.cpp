module deluge.ui.gfx.grid.clip_transition;
import std.compat;

import deluge.base.contract;
import deluge.ui.gfx.grid.tween;
import deluge.ui.gfx.palette;

namespace deluge::ui::gfx::grid {

namespace {

constexpr int32_t kMain = 16;
constexpr int32_t kMainMagnitude = 4; // log2(kMain): the explode's one divide is this shift
constexpr int32_t kSidebar = 2;
constexpr int32_t kRows = 8;
constexpr int32_t kCols = kMain + kSidebar;
constexpr int32_t kMuteCol = kMain;
constexpr int32_t kAuditionCol = kCols - 1;

using Occupancy = std::array<std::array<uint8_t, kCols>, kRows>;

/// @brief Smoothstep on a Q16 progress: the sidebar's colours change gently while its rows move fast.
uint16_t smooth_progress(uint16_t progress) {
	const uint32_t p = progress;
	const uint32_t p_squared = (p * p) >> 16;
	const uint32_t p_cubed = (p_squared * p) >> 16;
	return static_cast<uint16_t>(std::min<uint32_t>((3 * p_squared) - (2 * p_cubed), 65535));
}

/// @brief Draw @p colour at Q16 @p intensity over pad (@p x, @p y) of @p out, against @p occupancy.
void draw(PadGrid& out, Occupancy& occupancy, int32_t x, int32_t y, Color colour, int32_t intensity) {
	const auto ux = static_cast<uint8_t>(x);
	const auto uy = static_cast<uint8_t>(y);
	out.at(ux, uy) = draw_square(colour, intensity, out.at(ux, uy), &occupancy[uy][ux]);
}

/// @brief Where a position lands, Q16.16, and its Q16 weights on the two pads it straddles.
struct Straddle {
	int32_t first = 0;                ///< the lower of the two pads
	std::array<uint32_t, 2> weight{}; ///< on `first`, then on `first + 1`
};

Straddle straddle(int32_t big) {
	const auto upper = static_cast<uint16_t>(big);
	return {.first = big >> 16, .weight = {static_cast<uint16_t>(65535 - upper), upper}};
}

/// @brief The explode's source columns: where each lands, and the span of them that reaches the screen.
struct ExplodeColumns {
	std::array<Straddle, kMain> dest{};
	int32_t first = 0;
	int32_t end = kMain;
};

ExplodeColumns explode_columns(int32_t explodedness, int32_t x_start_big, int32_t x_width_big) {
	ExplodeColumns cols;
	for (int32_t x_source = 0; x_source < kMain; x_source++) {
		const int32_t x_source_big = x_source << 16;
		int32_t x_origin_big =
		    x_start_big
		    + static_cast<int32_t>((static_cast<int64_t>(x_width_big) * x_source_big) >> (kMainMagnitude + 16));
		// Each pad's origin sits on a whole square, rounded left, as the arranger shows it.
		x_origin_big &= ~static_cast<int32_t>(65535);
		const int32_t x_dest_big =
		    x_origin_big
		    + static_cast<int32_t>((static_cast<int64_t>(x_source_big - x_origin_big) * explodedness) >> 16);
		const int32_t x_dest = x_dest_big >> 16;
		// Sources that land off the screen narrow the walk.
		if (x_dest < -1) {
			cols.first = x_source + 1;
			continue;
		}
		if (x_dest >= kMain) {
			cols.end = x_source;
			break;
		}
		cols.dest[x_source] = straddle(x_dest_big);
	}
	return cols;
}

/// @brief Spread one source pad over the up to four pads its landing straddles.
void spread(PadGrid& out, Occupancy& occupancy, const Straddle& x, const Straddle& y, Color colour) {
	for (int32_t x_offset = 0; x_offset < 2; x_offset++) {
		const int32_t x_now = x.first + x_offset;
		if (x_now < 0) {
			continue;
		}
		if (x_now >= kMain) {
			break;
		}
		for (int32_t y_offset = 0; y_offset < 2; y_offset++) {
			const int32_t y_now = y.first + y_offset;
			if (y_now < 0) {
				continue;
			}
			if (y_now >= kRows) {
				break;
			}
			const uint32_t intensity = (y.weight[y_offset] * x.weight[x_offset]) >> 16;
			draw(out, occupancy, x_now, y_now, colour, static_cast<int32_t>(intensity));
		}
	}
}

/// @brief The rows a collapse still covers, which the grey past the clip's end spans.
struct GreyRows {
	int32_t bottom;
	int32_t top;
};

GreyRows grey_rows(int32_t to_row, int32_t progress) {
	return {.bottom = std::max<int32_t>(0, to_row - ((to_row * progress + 32768) >> 16)),
	        .top = std::min<int32_t>(kRows, to_row + 1 + (((kRows - to_row) * progress + 32768) >> 16))};
}

void grey_column(PadGrid& out, int32_t x, GreyRows rows) {
	for (int32_t y = rows.bottom; y < rows.top; y++) {
		out.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y)) = colors::grey;
	}
}

/// @brief What a collapse works out once a frame.
struct CollapseFrame {
	const ClipCollapse* c = nullptr;
	int32_t progress = 0;
	std::array<int32_t, kClipCollapseRows> position{}; ///< each moving row's position, Q16.16
	uint16_t mute_blend = 0;
	uint16_t keyboard_blend = 0;
};

/// @brief How far a keyboard's sidebar pad on moving row @p i has morphed into its session colour: the frame's
///        morph, held back until the row comes within three rows of the clip's.
uint16_t keyboard_morph(const CollapseFrame& f, size_t i) {
	const int32_t to_row = f.c->row_to[i];
	if (to_row < 0 || to_row >= kRows) {
		return f.keyboard_blend;
	}
	constexpr int32_t kBlendDistance = 3 * 65536;
	const int32_t distance = std::abs(f.position[i] - (to_row * 65536));
	if (distance >= kBlendDistance) {
		return 0;
	}
	// Q16 nearness: (kBlendDistance - distance) * 65535 / (3 << 16), as the shift and then the 32-bit divide by the
	// constant 3 (a multiply), which floor the same.
	const auto scaled = static_cast<uint32_t>((static_cast<uint64_t>(kBlendDistance - distance) * 65535) >> 16);
	const uint32_t nearness = scaled / 3;
	return std::min(f.keyboard_blend, smooth_progress(static_cast<uint16_t>(std::min<uint32_t>(nearness, 65535))));
}

/// @brief Scale both of a straddle's weights by Q16 @p amount.
void scale(Straddle& s, uint32_t amount) {
	s.weight[0] = (s.weight[0] * amount) >> 16;
	s.weight[1] = (s.weight[1] * amount) >> 16;
}

/// @brief Draw moving row @p i's pad of column @p col, with its sidebar arms.
void collapse_pad(const MarginedImage& from, const CollapseFrame& f, size_t i, int32_t col, PadGrid& out,
                  Occupancy& occupancy) {
	const ClipCollapse& c = *f.c;
	Color colour = from.pads[i][col];
	Straddle at = straddle(f.position[i]);
	if (c.keyboard_section_colour.has_value() && col >= kMain) {
		// A keyboard's sidebar takes the session colours of the row it meets.
		const Color session = col == kMuteCol ? c.mute_colour : *c.keyboard_section_colour;
		colour = Color::blend(session, colour, keyboard_morph(f, i));
	}
	else if (col == kAuditionCol) {
		// The audition column has no session counterpart: it fades in as the view expands, out as it collapses.
		scale(at, static_cast<uint32_t>(f.progress));
	}
	else if (col == kMuteCol) {
		if (c.expanding) {
			scale(at, f.mute_blend);
		}
		colour = Color::blend(colour, c.mute_colour, f.mute_blend);
	}
	if (at.first >= 0 && at.first < kRows) {
		draw(out, occupancy, col, at.first, colour, static_cast<int32_t>(at.weight[0]));
	}
	if (at.first >= -1 && at.first < kRows - 1) {
		draw(out, occupancy, col, at.first + 1, colour, static_cast<int32_t>(at.weight[1]));
	}
}

} // namespace

void explode_margined(const MarginedImage& from, int32_t explodedness, int32_t x_start_big, int32_t x_width_big,
                      int32_t y_origin_big, PadGrid& out) {
	deluge::contract::expects(out.dims() == kDelugeGrid);
	out.clear();
	Occupancy occupancy{};
	const ExplodeColumns cols = explode_columns(explodedness, x_start_big, x_width_big);
	// Source rows -1..8: margin row 0 is above the screen, 9 below it.
	for (int32_t y_source = -1; y_source <= kRows; y_source++) {
		const Straddle y = straddle(
		    y_origin_big
		    + static_cast<int32_t>((static_cast<int64_t>((y_source << 16) - y_origin_big) * explodedness) >> 16));
		const auto& row = from.pads[y_source + 1];
		const auto& row_occupancy = from.occupancy[y_source + 1];
		for (int32_t x_source = cols.first; x_source < cols.end; x_source++) {
			if (row_occupancy[x_source] != 0) {
				spread(out, occupancy, cols.dest[x_source], y, row[x_source]);
			}
		}
	}
}

void clip_collapse(const MarginedImage& from, const ClipCollapse& c, int32_t progress, PadGrid& out) {
	deluge::contract::expects(out.dims() == kDelugeGrid);
	deluge::contract::expects(c.rows <= kClipCollapseRows);
	out.clear();
	Occupancy occupancy{};

	CollapseFrame f{.c = &c, .progress = progress};
	for (size_t i = 0; i < c.rows; i++) {
		f.position[i] = int32_t{c.row_from[i]} * 65536 + (int32_t{c.row_to[i]} - c.row_from[i]) * (65536 - progress);
	}
	const auto clipped = static_cast<uint16_t>(std::min<int32_t>(progress, 65535));
	f.mute_blend = c.expanding ? smooth_progress(clipped) : clipped;
	// `progress` already runs backwards for a collapse, so one expression morphs both ways.
	f.keyboard_blend = c.keyboard_section_colour.has_value() ? smooth_progress(65535 - clipped) : 0;

	// Past the clip's end, and under triplets, the columns grey over the rows the collapse still covers.
	const int32_t to_row = c.row_to[0];
	const GreyRows grey = grey_rows(to_row, progress);
	const int32_t x_end = std::clamp<int32_t>(c.grey_start, 0, kMain);
	for (int32_t x = 0; x < kMain; x++) {
		if (x >= x_end || ((c.undefined_cols >> x) & 1u) != 0) {
			grey_column(out, x, grey);
		}
	}

	for (int32_t col = 0; col < kCols; col++) {
		if (col < kMain && (col >= x_end || ((c.undefined_cols >> col) & 1u) != 0)) {
			continue;
		}
		// The session mute pad fades out under the mute column expanding out of it.
		if (c.expanding && col == kMuteCol && to_row >= 0 && to_row < kRows) {
			draw(out, occupancy, col, to_row, c.mute_colour, 65535 - f.mute_blend);
		}
		for (size_t i = 0; i < c.rows; i++) {
			if (from.occupancy[i][col] != 0) {
				collapse_pad(from, f, i, col, out, occupancy);
			}
		}
	}
}

} // namespace deluge::ui::gfx::grid
