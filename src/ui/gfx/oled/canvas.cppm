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

/// @file
/// @brief `Canvas`: a 1-bpp page-major drawing surface over caller-provided storage, and `OwnedCanvas`, one that
///        owns its framebuffer.

export module deluge.ui.gfx.oled.canvas;
import std.compat;

export import deluge.ui.gfx.oled.font;
export import deluge.ui.gfx.oled.geometry;
import deluge.base.contract;

export namespace deluge::ui::gfx::oled {

/// @brief 1-bpp column-major bitmap: `width` columns of `num_bytes_tall` bytes, bit 0 = top row.
struct Icon {
	const uint8_t* data;
	uint8_t width;
	uint8_t height;
	uint8_t num_bytes_tall;
};

enum class BorderRadius : uint8_t {
	Small = 0, //< 1px
	Big = 1    //< 2px
};

struct DrawLineOptions {
	bool thick{false};
	std::optional<uint8_t> min_x{std::nullopt};
	std::optional<uint8_t> max_x{std::nullopt};
	/// @brief Called for each pixel the line visits, if set.
	///
	/// A raw function pointer plus an opaque context (the pattern `ui/widgets/oled/columns.cppm` already
	/// uses) rather than a `std::function`: a `std::function` holding a capturing lambda
	/// heap-allocates, and `src/ui/gfx/README.md` forbids allocation in this library.
	/// `callback_ctx` is passed back unchanged.
	void (*point_callback)(Point, void*) = nullptr;
	void* callback_ctx = nullptr;
};

/// @brief A non-owning 1-bpp page-major drawing surface over caller-provided storage.
///
/// The panel size arrives as a value (\ref Geometry), so the same code draws on any
/// OLED-like surface: `bytes()[page * width + x]`, bit `b` of that byte being row
/// `page * 8 + b`. Nothing here knows about the board, the settings or the display driver.
class Canvas {
public:
	/// @brief Construct a canvas over caller-owned storage with the given panel geometry.
	///
	/// @param storage At least `g.bytes()` bytes of caller-owned storage. Not copied; the
	///                caller keeps it alive for as long as the canvas is used.
	/// @param g Panel geometry.
	///
	/// @pre `storage.size() >= g.bytes()`. A shorter span is a programming error, not a runtime
	///      condition to recover from -- the canvas would index off the end of it on the first
	///      draw call. Enforced below via `deluge::contract::expects`.
	constexpr Canvas(std::span<uint8_t> storage, Geometry g) : geometry_(g) {
		// Body form rather than a member initialiser so the check runs FIRST: `storage.first(n)`
		// with n > storage.size() is itself undefined, so it must not happen before the check.
		// `expects`, not assert: this survives -DNDEBUG.
		deluge::contract::expects(storage.size() >= g.bytes());
		bytes_ = storage.first(g.bytes());
		clip_box_ = whole_canvas();
	}

	/// @brief The geometry this canvas was built with.
	/// @return The canvas's geometry.
	[[nodiscard]] constexpr Geometry geometry() const { return geometry_; }

	/// @{
	/// @name Clipping
	///
	/// A clip rectangle bounds *every* drawing routine below, pixel for pixel: a glyph, an icon
	/// or a rounded invert that straddles the boundary draws the part that is inside and nothing
	/// else.
	///
	/// The rectangle is in canvas coordinates and is half-open in the usual \ref Rect way
	/// (`x .. right()-1`, `y .. bottom()-1`). It is stored resolved to four inclusive ints,
	/// intersected with the canvas once per call to set_clip(), so no drawing loop ever reads a
	/// `std::optional`.
	///
	/// @note With no clip set (the default), the routines behave exactly as they did before
	///       clipping existed -- the clip simply starts out as the whole canvas (unclamped).

	/// @brief Restrict subsequent drawing to \p r.
	///
	/// An empty or wholly off-canvas rectangle means "draw nothing", which is the useful answer
	/// for a region scrolled out of view.
	///
	/// @param r The new clip rectangle, in canvas coordinates.
	void set_clip(Rect r);

	/// @brief Drop the clip: subsequent drawing is bounded only by the canvas.
	void clear_clip();

	/// @brief The clip as last set, or `std::nullopt` if none is.
	///
	/// Unclamped -- this returns what was passed in, so a caller (\ref
	/// deluge::ui::widgets::oled::ClipScope) can save and restore it.
	/// @return The current clip rectangle, or `std::nullopt`.
	[[nodiscard]] constexpr std::optional<Rect> clip() const { return clip_; }
	/// @}

	/// @brief The framebuffer, page-major (see class documentation for the byte layout).
	/// @return The framebuffer bytes.
	constexpr std::span<uint8_t> bytes() { return bytes_; }
	/// @copydoc bytes()
	[[nodiscard]] constexpr std::span<const uint8_t> bytes() const { return bytes_; }

	/// @brief The first byte of page \p p (i.e. of pixel rows `p * 8` to `p * 8 + 7`).
	/// @param p Page index.
	/// @return Pointer into the framebuffer at the start of that page.
	constexpr uint8_t* page(uint32_t p) { return &bytes_[p * geometry_.width]; }

	/// @{
	/// @name Rendering routines

	/// @brief Clear the entire image -- or, when a clip is set, the clipped part of it.
	constexpr void clear() {
		if (clip_.has_value()) {
			clear_area_exact(clip_box_.min_x, clip_box_.min_y, clip_box_.max_x, clip_box_.max_y);
			return;
		}
		// Takes about 1 fast-timer tick (whereas entire rendering takes around 8 to 15).
		// So, not worth trying to use DMA here or anything.
		std::fill(bytes_.begin(), bytes_.end(), 0);
	};

	/// @brief Clear only a subset of the image.
	///
	/// @param min_x minimum X coordinate, inclusive
	/// @param min_y minimum Y coordinate, inclusive
	/// @param max_x maximum X coordinate, inclusive
	/// @param max_y maximum Y coordinate, inclusive
	void clear_area_exact(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y);

	/// Set a single pixel
	void draw_pixel(int32_t x, int32_t y);

	/// Clear a single pixel
	void clear_pixel(int32_t x, int32_t y);

	/// Invert a single pixel
	void invert_pixel(int32_t x, int32_t y);

	/// Draw a horizontal line.
	///
	/// @param pixel_y Y coordinate of the line to draw
	/// @param start_x Starting X coordinate, inclusive
	/// @param end_x Ending X coordinate, inclusive
	void draw_horizontal_line(int32_t pixel_y, int32_t start_x, int32_t end_x);

	/// Draw a vertical line.
	///
	/// @param pixel_x X coordinate of the line
	/// @param start_y Y coordinate of the line, inclusive
	/// @param end_y Y coordinate of the line, inclusive
	void draw_vertical_line(int32_t pixel_x, int32_t start_y, int32_t end_y);

	/// Draw a line using Bresenham algorithm
	/// @param x0 Start X coordinate of the line
	/// @param y0 Start Y coordinate of the line
	/// @param x1 End X coordinate of the line
	/// @param y1 End Y coordinate of the line
	/// @param options Draw options
	void draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, const DrawLineOptions& options = {});

	/// Draw a 1-px wide rectangle.
	///
	/// @param min_x Minimum X coordinate, inclusive
	/// @param min_y Minimum Y coordinate, inclusive
	/// @param max_x Maximum X coordinate, inclusive
	/// @param max_y Maximum Y coordinate, inclusive
	void draw_rectangle(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y);

	/// @brief Draw a 1-px wide rectangle with rounded corners.
	///
	/// @param min_x Minimum X coordinate, inclusive
	/// @param min_y Minimum Y coordinate, inclusive
	/// @param max_x Maximum X coordinate, inclusive
	/// @param max_y Maximum Y coordinate, inclusive
	/// @param radius Corner radius
	/// @param rounded When false, the corners are square (the caller's policy decides)
	void draw_rectangle_rounded(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y,
	                            BorderRadius radius = BorderRadius::Small, bool rounded = true);

	/// Draw a circle using Bresenham algorithm
	///
	/// @param center_x Center X coordinate
	/// @param center_y Center Y coordinate
	/// @param radius Circle radius
	void draw_circle(int32_t center_x, int32_t center_y, int32_t radius, bool fill = false);

	/// @brief Draws a string in @p f: each glyph at its own width, with the font's spacing and kerning.
	///
	/// @param str The string.
	/// @param pixel_x X coordinate of the string's left edge.
	/// @param pixel_y Y coordinate of the top of the string's line.
	/// @param f The font.
	/// @param scroll_pos Pixels the string has scrolled left: what lies before it is not drawn.
	/// @param end_x Exclusive right edge, or \ref kEdge for the canvas width. Glyphs are clipped to it,
	///              so nothing is drawn at or past end_x.
	void draw_string(std::string_view str, int32_t pixel_x, int32_t pixel_y, FontId f, int32_t scroll_pos = 0,
	                 int32_t end_x = kEdge);

	/// @brief Draws a string in @p f, every character advancing exactly @p advance pixels with its glyph centred in
	///        that width; the font's kerning still applies.
	///
	/// @param str The string.
	/// @param pixel_x X coordinate of the string's left edge.
	/// @param pixel_y Y coordinate of the top of the string's line.
	/// @param f The font.
	/// @param advance Each character's advance in pixels.
	/// @param scroll_pos Pixels the string has scrolled left: what lies before it is not drawn.
	/// @param end_x Exclusive right edge, or \ref kEdge for the canvas width.
	void draw_string_fixed_advance(std::string_view str, int32_t pixel_x, int32_t pixel_y, FontId f, int32_t advance,
	                               int32_t scroll_pos = 0, int32_t end_x = kEdge);

	/// @brief Draws a string in @p f centred on @p centre_x.
	///
	/// @param str The string.
	/// @param pixel_y Y coordinate of the top of the string's line.
	/// @param f The font.
	/// @param centre_x X coordinate to centre on, or \ref kCentre for the canvas centre.
	void draw_string_centred(std::string_view str, int32_t pixel_y, FontId f, int32_t centre_x = kCentre);

	/// @brief Draws a string in @p f centred in a box: trims from the end (at most 24 characters considered) until it
	///        fits inside @p box_width less 3 pixels, then centres; an odd leftover pixel goes on the left.
	///
	/// @param str The string.
	/// @param box_x X coordinate of the box's left edge.
	/// @param pixel_y Y coordinate of the top of the string's line.
	/// @param f The font.
	/// @param box_width The box's width in pixels.
	void draw_string_fitted(std::string_view str, int32_t box_x, int32_t pixel_y, FontId f, int32_t box_width);

	/// @brief Draws a string in @p f centred across the canvas, in a smaller font at a fixed advance when @p f's
	///        nominal advance would not fit it.
	///
	/// The smaller font is the largest whose line is no taller than @p f's line scaled by the advance that fits; the
	/// string is moved down by half the height it lost.
	/// @param str The string.
	/// @param pixel_y Y coordinate of the top of @p f's line.
	/// @param f The font, when it fits.
	void draw_string_centred_shrink_if_necessary(std::string_view str, int32_t pixel_y, FontId f);

	/// @brief Draws a string in @p f ending at @p right_x.
	///
	/// @param str The string.
	/// @param pixel_y Y coordinate of the top of the string's line.
	/// @param f The font.
	/// @param right_x Exclusive X coordinate of the string's right edge, or \ref kEdge for the canvas width.
	void draw_string_align_right(std::string_view str, int32_t pixel_y, FontId f, int32_t right_x = kEdge);

	/// @brief Draws one character in @p f, its glyph centred in a box @p box_width wide.
	///
	/// @param the_char The character.
	/// @param pixel_x X coordinate of the box's left edge.
	/// @param pixel_y Y coordinate of the top of the character's line.
	/// @param f The font.
	/// @param box_width The box's width in pixels.
	/// @param scroll_pos Columns of the glyph scrolled off its left.
	/// @param end_x Exclusive right edge, or \ref kEdge for the canvas width.
	void draw_char(uint8_t the_char, int32_t pixel_x, int32_t pixel_y, FontId f, int32_t box_width,
	               int32_t scroll_pos = 0, int32_t end_x = kEdge);

	/// Draw a "graphic".
	///
	/// The provided \ref graphic array is used as a bit mask and added to the existing content.
	///
	/// @param graphic Pointer to the start of an array representing the graphic.
	/// @param start_x X coodinate of the left edge of the graphic
	/// @param start_y Y coordinate of the top of the graphic
	/// @param width Width of the graphic in pixels
	/// @param height Height of the graphic in pixels
	/// @param num_bytes_tall Number of bytes in the Y direction, determines the stride in the graphic array
	void draw_graphic_multi_line(uint8_t const* graphic, int32_t start_x, int32_t start_y, int32_t width,
	                             int32_t height = 8, int32_t num_bytes_tall = 1, bool reversed = false);

	/// Draw an icon.
	///
	/// @param icon Reference to the icon
	/// @param x X coodinate of the left edge of the icon
	/// @param y Y coordinate of the top of the icon
	/// @param reversed Should reverse the icon horizontally
	void draw_icon(const Icon& icon, int32_t x, int32_t y, bool reversed = false);

	/// Draw an icon, centered between the provided start_x and start_x + total_width
	///
	/// @param icon Reference to the icon
	/// @param start_x Beginning X coordinate for center calculation
	/// @param total_width Total width for center calculation
	/// @param y Y coordinate of the top of the icon
	/// @param reversed Should reverse the icon horizontally
	void draw_icon_centered(const Icon& icon, int32_t start_x, int32_t total_width, int32_t y, bool reversed = false);

	/// Draw a screen title and underline it.
	///
	/// @param text Title text
	void draw_screen_title(std::string_view text, bool draw_separator = true);

	/// Invert an area of the canvas.
	///
	/// @param x_min Minimum X coordinate, inclusive
	/// @param width Width of the region to invert. End coordinate is excluded.
	/// @param start_y Minimum Y coordinate, inclusive
	/// @param end_y Maximum Y coordinate, inclusive
	void invert_area(int32_t x_min, int32_t width, int32_t start_y, int32_t end_y);

	/// @brief Invert an area of the canvas with rounded corners.
	///
	/// @param x_min Minimum X coordinate, inclusive
	/// @param width Width of the region to invert. End coordinate is excluded.
	/// @param start_y Minimum Y coordinate, inclusive
	/// @param end_y Maximum Y coordinate, inclusive
	/// @param radius Corner radius
	/// @param rounded When false, the corners are left inverted (the caller's policy decides)
	void invert_area_rounded(int32_t x_min, int32_t width, int32_t start_y, int32_t end_y,
	                         BorderRadius radius = BorderRadius::Small, bool rounded = true);

	/// @}

private:
	/// The body of draw_string and draw_string_fixed_advance: each character advances @p fixed_advance when it
	/// holds a value, else its own width and spacing with kerning.
	void draw_run(std::string_view str, int32_t pixel_x, int32_t pixel_y, FontId f,
	              std::optional<int32_t> fixed_advance, int32_t scroll_pos, int32_t end_x);

	/// The region a drawing routine may touch: the clip intersected with the canvas, as four
	/// *inclusive* coordinates. Resolved once when the clip is set rather than per pixel, so the
	/// byte loops below cost one extra compare (or one extra `&`) and never touch a
	/// `std::optional`. `max < min` on either axis means "nothing is drawable".
	struct ClipBox {
		int32_t min_x, min_y, max_x, max_y;
	};

	[[nodiscard]] constexpr ClipBox whole_canvas() const {
		return ClipBox{.min_x = 0, .min_y = 0, .max_x = geometry_.width - 1, .max_y = geometry_.height - 1};
	}

	/// Which bits of \p page the clip lets through, bit `b` being row `page * 8 + b`. 0xFF when
	/// the whole page is inside, 0 when none of it is. This is how the blitting routines --
	/// which write whole bytes -- clip vertically without a per-pixel test.
	uint8_t clip_page_mask(int32_t page) const;

	/// Clamp a rectangle to the clip (and so to the canvas). Returns false if nothing survives.
	bool clip_rect(int32_t& min_x, int32_t& min_y, int32_t& max_x, int32_t& max_y) const;

	std::span<uint8_t> bytes_;
	Geometry geometry_;
	/// The resolved clip. Always valid; `whole_canvas()` until someone narrows it.
	ClipBox clip_box_{};
	/// The clip exactly as handed to \ref set_clip, for \ref clip() to give back. Read only by
	/// save/restore code, never by a drawing routine.
	std::optional<Rect> clip_{};
};

/// @brief Framebuffers are DMA'd on the real hardware, so they want to start on a cache line.
///
/// == CACHE_LINE_SIZE in board_config.h (RZ/A1, 32-byte line); gfx must not include that header.
/// Revisit for a board with a 64-byte line.
inline constexpr size_t kFramebufferAlignment = 32;

/// @brief A \ref Canvas that owns its (statically sized, aligned) storage.
///
/// @tparam G Panel geometry, fixed at compile time.
/// @tparam Align Byte alignment of the storage; defaults to kFramebufferAlignment.
template <Geometry G, size_t Align = kFramebufferAlignment>
class OwnedCanvas : public Canvas {
public:
	OwnedCanvas() : Canvas(store_, G) {}
	OwnedCanvas(const OwnedCanvas&) = delete;
	OwnedCanvas& operator=(const OwnedCanvas&) = delete;

private:
	alignas(Align) uint8_t store_[G.bytes()]{};
};

} // namespace deluge::ui::gfx::oled
