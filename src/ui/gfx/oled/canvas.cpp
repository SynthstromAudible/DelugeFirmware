/*
 * Copyright © 2024 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

module deluge.ui.gfx.oled.canvas;
import std.compat;

import deluge.ui.gfx.oled.font;

using deluge::ui::gfx::oled::Canvas;

void Canvas::set_clip(Rect r) {
	clip_ = r;
	// Resolved against the canvas here, once, so nothing downstream has to. A degenerate or
	// off-canvas rectangle comes out with max < min, which every routine below reads as "empty".
	clip_box_ = ClipBox{std::max<int32_t>(r.x, 0), std::max<int32_t>(r.y, 0),
	                    std::min<int32_t>(r.right() - 1, geometry_.width - 1),
	                    std::min<int32_t>(r.bottom() - 1, geometry_.height - 1)};
}

void Canvas::clear_clip() {
	clip_.reset();
	clip_box_ = whole_canvas();
}

uint8_t Canvas::clip_page_mask(int32_t page) const {
	const int32_t top = page << 3;
	const int32_t bottom = top + 7;
	if (clip_box_.max_y < top || clip_box_.min_y > bottom || clip_box_.max_x < clip_box_.min_x) {
		return 0;
	}
	uint8_t mask = 0xFF;
	if (clip_box_.min_y > top) {
		mask &= static_cast<uint8_t>(0xFF << (clip_box_.min_y - top));
	}
	if (clip_box_.max_y < bottom) {
		mask &= static_cast<uint8_t>(0xFF >> (bottom - clip_box_.max_y));
	}
	return mask;
}

bool Canvas::clip_rect(int32_t& min_x, int32_t& min_y, int32_t& max_x, int32_t& max_y) const {
	if (max_x < min_x || max_y < min_y) {
		return false;
	}

	min_x = std::max(min_x, clip_box_.min_x);
	min_y = std::max(min_y, clip_box_.min_y);
	max_x = std::min(max_x, clip_box_.max_x);
	max_y = std::min(max_y, clip_box_.max_y);
	// Clamping can cross the bounds over (the rectangle was entirely outside, or the clip itself
	// is empty), which is exactly the "nothing survives" case.
	return min_x <= max_x && min_y <= max_y;
}

void Canvas::clear_area_exact(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y) {
	if (!clip_rect(min_x, min_y, max_x, max_y)) {
		return;
	}

	int32_t first_row = min_y >> 3;
	int32_t last_row = max_y >> 3;

	int32_t first_complete_row = first_row;
	int32_t last_complete_row = last_row;

	int32_t last_row_pixel_within = max_y & 7;
	bool will_do_last_row = (last_row_pixel_within != 7);
	uint8_t last_row_mask = 255 << (last_row_pixel_within + 1);

	// First row
	int32_t first_row_pixel_within = min_y & 7;
	if (first_row_pixel_within) {
		first_complete_row++;
		uint8_t first_row_mask = ~(255 << first_row_pixel_within);
		if (will_do_last_row && first_row == last_row) {
			// Both edges in this band: keep the rows above the area and the rows below it.
			first_row_mask |= last_row_mask;
		}
		for (int32_t x = min_x; x <= max_x; x++) {
			bytes_[first_row * geometry_.width + x] &= first_row_mask;
		}

		if (first_row == last_row) {
			return;
		}
	}

	// Last row
	if (will_do_last_row) {
		last_complete_row--;
		for (int32_t x = min_x; x <= max_x; x++) {
			bytes_[last_row * geometry_.width + x] &= last_row_mask;
		}
	}

	for (int32_t row = first_complete_row; row <= last_complete_row; row++) {
		std::fill_n(&bytes_[row * geometry_.width + min_x], max_x - min_x + 1, uint8_t{0});
	}
}

void Canvas::draw_pixel(int32_t x, int32_t y) {
	if (x < clip_box_.min_x || x > clip_box_.max_x || y < clip_box_.min_y || y > clip_box_.max_y) {
		return;
	}

	int32_t y_row = y >> 3;
	bytes_[y_row * geometry_.width + x] |= 1 << (y & 0x7);
}

void Canvas::clear_pixel(int32_t x, int32_t y) {
	if (x < clip_box_.min_x || x > clip_box_.max_x || y < clip_box_.min_y || y > clip_box_.max_y) {
		return;
	}

	int32_t y_row = y >> 3;
	bytes_[y_row * geometry_.width + x] &= ~(1 << (y & 0x7));
}

void Canvas::invert_pixel(int32_t x, int32_t y) {
	if (x < clip_box_.min_x || x > clip_box_.max_x || y < clip_box_.min_y || y > clip_box_.max_y) {
		return;
	}

	int32_t y_row = y >> 3;
	bytes_[y_row * geometry_.width + x] ^= 1 << (y & 0x7);
}

// NB: end_x here is an ordinary inclusive coordinate, not a kEdge-defaulted parameter — a
// negative end_x means "entirely off the left of the canvas" and must clip away, as callers
// like draw_rectangle (max_x - 1) and draw_circle (cx + x) rely on.
void Canvas::draw_horizontal_line(int32_t pixel_y, int32_t start_x, int32_t end_x) {
	if (pixel_y < clip_box_.min_y || pixel_y > clip_box_.max_y || end_x < start_x) {
		return;
	}

	start_x = std::max(start_x, clip_box_.min_x);
	end_x = std::min(end_x, clip_box_.max_x);
	if (end_x < start_x) {
		return;
	}

	uint8_t mask = 1 << (pixel_y & 7);

	uint8_t* __restrict__ current_pos = &bytes_[(pixel_y >> 3) * geometry_.width + start_x];
	uint8_t* const last_pos = current_pos + (end_x - start_x);
	do {
		*current_pos |= mask;
		current_pos++;
	} while (current_pos <= last_pos);
}

void Canvas::draw_vertical_line(int32_t pixel_x, int32_t start_y, int32_t end_y) {
	if (pixel_x < clip_box_.min_x || pixel_x > clip_box_.max_x || end_y < start_y) {
		return;
	}

	start_y = std::max(start_y, clip_box_.min_y);
	end_y = std::min(end_y, clip_box_.max_y);
	if (end_y < start_y) {
		return;
	}

	int32_t first_row_y = start_y >> 3;
	int32_t last_row_y = end_y >> 3;

	uint8_t first_row_mask = (255 << (start_y & 7));
	uint8_t last_row_mask = (255 >> (7 - (end_y & 7)));

	uint8_t* __restrict__ current_pos = &bytes_[first_row_y * geometry_.width + pixel_x];

	if (first_row_y == last_row_y) {
		uint8_t mask = first_row_mask & last_row_mask;
		*current_pos |= mask;
	}

	else {
		uint8_t* const final_pos = &bytes_[last_row_y * geometry_.width + pixel_x];

		// First row
		*current_pos |= first_row_mask;

		// Intermediate rows
		goto draw_solid;
		do {
			*current_pos = 255;
draw_solid:
			current_pos += geometry_.width;
		} while (current_pos != final_pos);

		// Last row
		*current_pos |= last_row_mask;
	}
}

void Canvas::draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, const DrawLineOptions& options) {
	const bool steep = std::abs(y1 - y0) > std::abs(x1 - x0);
	if (steep) {
		std::swap(x0, y0);
		std::swap(x1, y1);
	}
	if (x0 > x1) {
		std::swap(x0, x1);
		std::swap(y0, y1);
	}

	int32_t dx = x1 - x0;
	int32_t dy = std::abs(y1 - y0);
	int32_t error = dx / 2;
	int32_t y = y0;
	int32_t y_step = y0 < y1 ? 1 : -1;

	for (int32_t x = x0; x <= x1; x++) {
		int32_t actual_x = steep ? y : x;
		int32_t actual_y = steep ? x : y;

		if (options.max_x.has_value() && actual_x > options.max_x.value()) {
			return;
		}
		if (!options.min_x.has_value() || actual_x >= options.min_x.value()) {
			draw_pixel(actual_x, actual_y);

			if (options.thick) {
				draw_pixel(steep ? actual_x + 1 : actual_x, steep ? actual_y : actual_y - 1);
			}

			if (options.point_callback != nullptr) {
				options.point_callback({actual_x, actual_y}, options.callback_ctx);
			}
		}

		error -= dy;
		if (error < 0) {
			y += y_step;
			error += dx;
		}
	}
}

void Canvas::draw_rectangle(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y) {
	draw_vertical_line(min_x, min_y, max_y);
	draw_vertical_line(max_x, min_y, max_y);

	draw_horizontal_line(min_y, min_x + 1, max_x - 1);
	draw_horizontal_line(max_y, min_x + 1, max_x - 1);
}

void Canvas::draw_rectangle_rounded(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, BorderRadius radius,
                                    bool rounded) {
	if (!rounded) {
		draw_rectangle(min_x, min_y, max_x, max_y);
		return;
	}

	const int32_t radius_pixels = radius == BorderRadius::Small ? 1 : 2;

	draw_vertical_line(min_x, min_y + radius_pixels, max_y - radius_pixels);
	draw_vertical_line(max_x, min_y + radius_pixels, max_y - radius_pixels);
	draw_horizontal_line(min_y, min_x + radius_pixels, max_x - radius_pixels);
	draw_horizontal_line(max_y, min_x + radius_pixels, max_x - radius_pixels);

	if (radius_pixels == 2) {
		draw_pixel(min_x + 1, min_y + 1); //< Top-left corner
		draw_pixel(max_x - 1, min_y + 1); //< Top-right corner
		draw_pixel(min_x + 1, max_y - 1); //< Bottom-left corner
		draw_pixel(max_x - 1, max_y - 1); //< Bottom-right corner
	}
}

namespace {
/// @brief Plots the eight points of a circle symmetric about (@p cx, @p cy) at offset (@p x, @p y), or, when
///        @p fill, the four horizontal spans between them.
void plot_circle_points(Canvas& canvas, bool fill, int32_t cx, int32_t cy, int32_t x, int32_t y) {
	if (fill) {
		// Fill horizontally between symmetric points
		canvas.draw_horizontal_line(cy + y, cx - x, cx + x);
		canvas.draw_horizontal_line(cy - y, cx - x, cx + x);
		canvas.draw_horizontal_line(cy + x, cx - y, cx + y);
		canvas.draw_horizontal_line(cy - x, cx - y, cx + y);
	}
	else {
		// Just outline
		canvas.draw_pixel(cx + x, cy + y);
		canvas.draw_pixel(cx - x, cy + y);
		canvas.draw_pixel(cx + x, cy - y);
		canvas.draw_pixel(cx - x, cy - y);
		canvas.draw_pixel(cx + y, cy + x);
		canvas.draw_pixel(cx - y, cy + x);
		canvas.draw_pixel(cx + y, cy - x);
		canvas.draw_pixel(cx - y, cy - x);
	}
}
} // namespace

void Canvas::draw_circle(int32_t center_x, int32_t center_y, int32_t radius, bool fill) {
	int32_t x = 0;
	int32_t y = radius;
	// Add a small bias for small radii — helps round out edges
	int32_t d = 1 - radius + (radius <= 6 ? 1 : 0);

	while (x <= y) {
		plot_circle_points(*this, fill, center_x, center_y, x, y);

		// normal midpoint update
		if (d < 0) {
			d += 2 * x + 3;
		}
		else {
			d += 2 * (x - y) + 5;
			y--;
		}
		x++;

		// Small tweak: for very small circles, gradually adjust d to round diagonals
		if (radius <= 5) {
			d += x % 2 == 0 ? 1 : 0;
		}
	}
}

void Canvas::draw_string(std::string_view str, int32_t pixel_x, int32_t pixel_y, FontId f, int32_t scroll_pos,
                         int32_t end_x) {
	draw_run(str, pixel_x, pixel_y, f, std::nullopt, scroll_pos, end_x);
}

void Canvas::draw_string_fixed_advance(std::string_view str, int32_t pixel_x, int32_t pixel_y, FontId f,
                                       int32_t advance, int32_t scroll_pos, int32_t end_x) {
	draw_run(str, pixel_x, pixel_y, f, advance, scroll_pos, end_x);
}

void Canvas::draw_run(std::string_view string, int32_t pixel_x, int32_t pixel_y, FontId f,
                      std::optional<int32_t> fixed_advance, int32_t scroll_pos, int32_t end_x) {
	if (end_x == kEdge) {
		end_x = geometry_.width;
	}

	const bool use_text_width = fixed_advance.has_value();
	int32_t advance_width = fixed_advance.value_or(0);
	int32_t draw_width = advance_width;
	// if the string is currently scrolling we want to identify the number of characters
	// that should be visible on the screen based on the current scroll position
	// to do iterate through each character in the string, based on its size in pixels
	// and compare that to the scroll position (which is also in pixels)
	// any characters before the scroll position are chopped off;
	if (scroll_pos != 0) {
		int32_t num_chars_to_chop_off = 0;
		int32_t width_of_chars_to_chop_off = 0;
		int32_t char_start_x = 0;
		auto chars_remaining = string.size();
		bool has_previous_char = false;
		uint8_t previous_char = 0;
		for (char const c : string) {
			const auto current_char = static_cast<uint8_t>(c);
			--chars_remaining;
			if (!use_text_width) {
				const int32_t char_spacing = char_spacing_px(current_char, f, chars_remaining == 0);
				advance_width = char_width_px(current_char, f) + char_spacing;
			}

			if (has_previous_char) {
				char_start_x += kerning_px(previous_char, current_char, f);
			}

			char_start_x += advance_width;

			// are we past the scroll position?
			// if so no more characters to chop off
			if (scroll_pos < char_start_x) {
				break;
			}
			// we haven't reached scroll position yet, so chop off this character, and track its width so the
			// scroll position can be adjusted by it
			num_chars_to_chop_off++;
			width_of_chars_to_chop_off += advance_width;
			previous_char = current_char;
			has_previous_char = true;
		}

		// chop off the characters before the scroll position
		string = string.substr(num_chars_to_chop_off);
		// adjust scroll position to indicate how far we've scrolled
		scroll_pos -= width_of_chars_to_chop_off;
	}

	// if we scrolled above, then the string and scroll_pos will have been adjusted
	// here we're going to draw the remaining characters in the string
	auto chars_remaining = string.size();
	bool has_previous_char = false;
	uint8_t previous_char = 0;
	for (char const c : string) {
		const auto current_char = static_cast<uint8_t>(c);
		--chars_remaining;
		if (!use_text_width) {
			const int32_t char_width = char_width_px(current_char, f);
			// draw_char centres the glyph inside this width. Keep that draw box independent of final-character
			// spacing, so the same glyph pixels do not shift when a word is drawn alone vs. as a prefix.
			const int32_t advance_spacing = char_spacing_px(current_char, f, chars_remaining == 0);
			const int32_t draw_spacing = char_spacing_px(current_char, f, false);
			advance_width = char_width + advance_spacing;
			draw_width = char_width + draw_spacing;
		}

		if (has_previous_char) {
			pixel_x += kerning_px(previous_char, current_char, f);
		}

		draw_char(current_char, pixel_x, pixel_y, f, draw_width, scroll_pos, end_x);

		// calculate the X coordinate to draw the next character
		pixel_x += (advance_width - scroll_pos);

		// if we've reached the end_x coordinate then we won't draw anymore characters
		if (pixel_x >= end_x) {
			break;
		}

		// no more scrolling
		scroll_pos = 0;
		previous_char = current_char;
		has_previous_char = true;
	}
}

void Canvas::draw_string_centred(std::string_view str, int32_t pixel_y, FontId f, int32_t centre_x) {
	if (centre_x == kCentre) {
		centre_x = geometry_.width / 2;
	}
	draw_string(str, centre_x - (string_width_px(str, f) >> 1), pixel_y, f);
}

void Canvas::draw_string_fitted(std::string_view str, int32_t box_x, int32_t pixel_y, FontId f, int32_t box_width) {
	constexpr size_t kMaxChars = 24;
	str = str.substr(0, std::min(str.size(), kMaxChars));

	// Trim characters from the end until it fits.
	int32_t string_width = string_width_px(str, f);
	while (string_width >= box_width - 3 && !str.empty()) {
		str.remove_suffix(1);
		string_width = string_width_px(str, f);
	}

	// When it can't be centred exactly, the leftover pixel goes on the left: 1px right of centre beats 1px left.
	const int32_t leftover = box_width - string_width;
	const int32_t padding = (leftover / 2) + (leftover % 2 != 0 ? 1 : 0);
	draw_string(str, box_x + padding, pixel_y, f);
}

void Canvas::draw_string_centred_shrink_if_necessary(std::string_view str, int32_t pixel_y, FontId f) {
	if (str.empty()) {
		return;
	}
	const Font& face = font(f);
	const int32_t text_width = face.nominal_advance;
	const int32_t text_height = face.line_height;
	const auto max_text_width =
	    static_cast<int32_t>(static_cast<uint32_t>(geometry_.width) / static_cast<uint32_t>(str.length()));
	if (text_width <= max_text_width) {
		const auto pixel_x =
		    static_cast<int32_t>((static_cast<uint32_t>(geometry_.width) - text_width * str.length()) >> 1);
		draw_string(str, pixel_x, pixel_y, f, 0, geometry_.width);
		return;
	}

	// The largest font whose line is no taller than this one's, scaled by the advance that fits.
	const auto scaled_height =
	    static_cast<int32_t>(static_cast<uint32_t>(text_height * max_text_width) / static_cast<uint32_t>(text_width));
	FontId smaller = FontId::Px5;
	if (scaled_height >= 20) {
		smaller = FontId::MetricBold20;
	}
	else if (scaled_height >= 13) {
		smaller = FontId::MetricBold13;
	}
	else if (scaled_height >= 10) {
		smaller = FontId::MetricBold9;
	}
	else if (scaled_height >= 7) {
		smaller = FontId::Apple7;
	}
	const int32_t height_diff = text_height - font(smaller).line_height;
	const auto pixel_x =
	    static_cast<int32_t>((static_cast<uint32_t>(geometry_.width) - max_text_width * str.length()) >> 1);
	draw_string_fixed_advance(str, pixel_x, pixel_y + (height_diff >> 1), smaller, max_text_width, 0, geometry_.width);
}

void Canvas::draw_string_align_right(std::string_view str, int32_t pixel_y, FontId f, int32_t right_x) {
	if (right_x == kEdge) {
		right_x = geometry_.width;
	}
	draw_string(str, right_x - string_width_px(str, f), pixel_y, f);
}

void Canvas::draw_char(uint8_t the_char, int32_t pixel_x, int32_t pixel_y, FontId f, int32_t box_width,
                       int32_t scroll_pos, int32_t end_x) {
	if (end_x == kEdge) {
		end_x = geometry_.width;
	}

	int32_t char_index = glyph_index(the_char);
	if (char_index <= 0) {
		return;
	}

	const Font& face = font(f);
	const int32_t rows = face.rows;
	pixel_y += face.y_adjust;
	const Glyph& glyph = face.glyphs[char_index];
	const uint8_t* bitmap = face.bitmap.data();
	pixel_x += (box_width - glyph.width) >> 1;

	if (pixel_x < 0) {
		scroll_pos += -pixel_x;
		pixel_x = 0;
	}

	int32_t bytes_per_col = ((rows - 1) >> 3) + 1;

	// Clip glyphs to the same exclusive right edge that the side scroller clears.
	int32_t text_width = std::min<int32_t>(glyph.width - scroll_pos, end_x - pixel_x);
	if (text_width <= 0) {
		return;
	}
	draw_graphic_multi_line(&bitmap[glyph.bitmap_index + scroll_pos * bytes_per_col], pixel_x, pixel_y, text_width,
	                        rows, bytes_per_col);
}

void Canvas::draw_graphic_multi_line(uint8_t const* graphic, int32_t start_x, int32_t start_y, int32_t width,
                                     int32_t height, int32_t num_bytes_tall, bool reversed) {
	if (reversed) {
		// gfx does not allocate in drawing paths, so this uses a stack buffer rather than a
		// std::vector. The largest reversed graphic actually drawn is an icon (<= 32 columns),
		// so kMaxReversed is plenty.
		constexpr size_t kMaxReversed = 512;
		uint8_t reversed_graphic[kMaxReversed];
		const size_t n = static_cast<size_t>(width) * static_cast<size_t>(num_bytes_tall);
		if (n > kMaxReversed) {
			return; // larger reversed graphics do not exist; drawing nothing beats overflowing
		}
		for (int32_t col = 0; col < width; ++col) {
			int32_t input_index = col * num_bytes_tall;
			int32_t reversed_col = width - 1 - col;
			int32_t output_index = reversed_col * num_bytes_tall;
			for (int32_t byte = 0; byte < num_bytes_tall; ++byte) {
				reversed_graphic[output_index + byte] = graphic[input_index + byte];
			}
		}
		return draw_graphic_multi_line(reversed_graphic, start_x, start_y, width, height, num_bytes_tall);
	}

	int32_t row_on_display = start_y >> 3;
	int32_t y_offset = start_y & 7;
	int32_t row_on_graphic = 0;

	// A first row off the top or bottom of the panel, or a negative start_x, would write outside
	// the framebuffer -- now that the storage belongs to the caller, refuse those outright. No
	// on-canvas draw can reach this, so the rendered output for valid input is unchanged.
	if (row_on_display < 0 || row_on_display >= static_cast<int32_t>(geometry_.pages()) || start_x < 0
	    || start_x >= geometry_.width || width <= 0) {
		return;
	}

	if (width > geometry_.width - start_x) {
		width = geometry_.width - start_x;
	}

	// Horizontal clipping: drop whole columns off each end. Skipping columns on the left means
	// starting further into the graphic -- one column is `num_bytes_tall` bytes -- which stays
	// correct through the middle-row loop below, since that only ever advances the base pointer
	// by whole rows.
	const int32_t columns_before = clip_box_.min_x - start_x;
	if (columns_before > 0) {
		graphic += static_cast<ptrdiff_t>(columns_before) * num_bytes_tall;
		start_x += columns_before;
		width -= columns_before;
	}
	if (width > clip_box_.max_x - start_x + 1) {
		width = clip_box_.max_x - start_x + 1;
	}
	if (width <= 0) {
		return;
	}

	// Vertical clipping: the writes below are whole bytes, so the clip becomes a per-page bit
	// mask. Computed once per page, never per pixel; 0xFF (a no-op) whenever no clip is set.
	uint8_t page_mask = clip_page_mask(row_on_display);

	// First row
	uint8_t* __restrict__ current_pos = &bytes_[row_on_display * geometry_.width + start_x];
	uint8_t const* end_pos = current_pos + width;
	uint8_t const* __restrict__ graphic_pos = graphic;

	while (current_pos < end_pos) {
		*current_pos |= (*graphic_pos << y_offset) & page_mask;
		current_pos++;
		graphic_pos += num_bytes_tall;
	}

	int32_t y_offset_negative = 8 - y_offset;

	// Do middle rows
	while (true) {
		row_on_display++;
		if (row_on_display >= static_cast<int32_t>(geometry_.pages())) {
			return;
		}
		page_mask = clip_page_mask(row_on_display);

		row_on_graphic++;
		if (height <= ((row_on_graphic << 3) - y_offset)) {
			return; // If no more of graphic to draw...
		}

		current_pos = &bytes_[row_on_display * geometry_.width + start_x];
		end_pos = current_pos + width;
		graphic_pos = graphic++; // Takes value before we increment

		if (row_on_graphic >= num_bytes_tall) {
			break; // If only drawing that remains is final row of graphic...
		}

		while (current_pos < end_pos) {
			// Cleverly read 2 bytes in one go. Doesn't really speed things up. I should try addressing display
			// vertically, so I can do 32 bits in one go on both the graphic and the display...
			//
			// memcpy, not `*(uint16_t*)graphic_pos`: the cast reads a uint16_t through a uint8_t*,
			// which is both a strict-aliasing violation and a potentially unaligned load (graphic
			// data is byte-aligned). Both compilers lower this memcpy to the same single load.
			uint16_t data = 0;
			std::memcpy(&data, graphic_pos, sizeof data);
			*current_pos |= static_cast<uint8_t>(data >> y_offset_negative) & page_mask;

			//*current_pos |= (*graphic_pos >> y_offset_negative) | (*(graphic_pos + 1) << y_offset);
			current_pos++;
			graphic_pos += num_bytes_tall;
		}
	}

	// Final row
	while (current_pos < end_pos) {
		*current_pos |= (*graphic_pos >> y_offset_negative) & page_mask;
		current_pos++;
		graphic_pos += num_bytes_tall;
	}
}

void Canvas::draw_icon(const Icon& icon, int32_t x, int32_t y, bool reversed) {
	draw_graphic_multi_line(icon.data, x, y, icon.width, icon.height, icon.num_bytes_tall, reversed);
}

void Canvas::draw_icon_centered(const Icon& icon, int32_t start_x, int32_t total_width, int32_t y, bool reversed) {
	int32_t padding = (total_width - icon.width) >> 1;
	draw_icon(icon, start_x + padding, y, reversed);
}

/// Draw a screen title and underline it.
///
/// @param text Title text
void Canvas::draw_screen_title(std::string_view title, bool draw_separator) {
	constexpr int32_t extra_y = 1;
	const int32_t start_y = extra_y + geometry_.visible_top;
	// Depends on panel geometry (visible_top), so this can't be a compile-time constant.
	const int32_t separator_y = 12 + geometry_.visible_top;

	draw_string(title, 0, start_y, FontId::MetricBold9);

	if (draw_separator) {
		draw_horizontal_line(separator_y, 0, geometry_.width - 1);
	}
}

void Canvas::invert_area(int32_t x_min, int32_t width, int32_t start_y, int32_t end_y) {
	int32_t x_max = x_min + width - 1;
	if (!clip_rect(x_min, start_y, x_max, end_y)) {
		return;
	}
	width = x_max - x_min + 1;

	int32_t first_row_y = start_y >> 3;
	int32_t last_row_y = end_y >> 3;

	uint8_t current_row_mask = (255 << (start_y & 7));
	uint8_t last_row_mask = (255 >> (7 - (end_y & 7)));

	// For each row
	for (int32_t row_y = first_row_y; row_y <= last_row_y; row_y++) {

		if (row_y == last_row_y) {
			current_row_mask &= last_row_mask;
		}

		uint8_t* __restrict__ current_pos = &bytes_[row_y * geometry_.width + x_min];
		uint8_t* const end_pos = current_pos + width;

		while (current_pos < end_pos) {
			*current_pos ^= current_row_mask;
			current_pos++;
		}

		current_row_mask = 0xFF;
	}
}

void Canvas::invert_area_rounded(int32_t x_min, int32_t width, int32_t start_y, int32_t end_y, BorderRadius radius,
                                 bool rounded) {
	invert_area(x_min, width, start_y, end_y);

	if (!rounded) {
		return;
	}

	const int32_t radius_pixels = radius == BorderRadius::Small ? 1 : 2;

	// restore corners back
	const int32_t x_max = x_min + width - 1;

	if (radius_pixels == 1) {
		// For 1px radius, clear just the corner pixels
		clear_pixel(x_min, start_y); // Top-left corner
		clear_pixel(x_max, start_y); // Top-right corner
		clear_pixel(x_min, end_y);   // Bottom-left corner
		clear_pixel(x_max, end_y);   // Bottom-right corner
	}
	else if (radius_pixels == 2) {
		// For 2px radius, clear 3 pixels per corner
		// Top-left corner
		clear_pixel(x_min, start_y);
		clear_pixel(x_min + 1, start_y);
		clear_pixel(x_min, start_y + 1);

		// Top-right corner
		clear_pixel(x_max, start_y);
		clear_pixel(x_max - 1, start_y);
		clear_pixel(x_max, start_y + 1);

		// Bottom-left corner
		clear_pixel(x_min, end_y);
		clear_pixel(x_min + 1, end_y);
		clear_pixel(x_min, end_y - 1);

		// Bottom-right corner
		clear_pixel(x_max, end_y);
		clear_pixel(x_max - 1, end_y);
		clear_pixel(x_max, end_y - 1);
	}
}
