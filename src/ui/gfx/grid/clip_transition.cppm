/// @file
/// @brief The frames of a clip's transitions to and from session and arranger: the explode over the destination's
///        image with its off-screen rows, and an instrument clip's rows collapsing into (or expanding out of) its
///        session row.
export module deluge.ui.gfx.grid.clip_transition;
import std.compat;

export import deluge.ui.gfx.color;
export import deluge.ui.gfx.grid.pad_grid;

export namespace deluge::ui::gfx::grid {

/// @brief A margined image's rows: the screen's eight and one off it above and below.
inline constexpr size_t kMarginedRows = 10;
/// @brief A margined image's columns: the main pads and the sidebar.
inline constexpr size_t kMarginedCols = 18;

/// @brief A destination's image with the rows just off the screen: row 0 is above the screen, rows 1..8 the screen,
///        row 9 below.
///
/// Legacy's transition store (`PadLEDs::imageStore` (`origin/main:src/deluge/hid/led/pad_leds.h`) with
/// `occupancyMaskStore`), as session and arranger fill it.
struct MarginedImage {
	std::array<std::array<Color, kMarginedCols>, kMarginedRows> pads{};
	/// Each pad's occupancy, 0..64: a pad at 0 is skipped however it is coloured, so a black pad can still be drawn.
	std::array<std::array<uint8_t, kMarginedCols>, kMarginedRows> occupancy{};
};

/// @brief The explode (or, run backwards, the implode) between a clip's pad and its view, over @p from's rows,
///        off-screen ones included.
///
/// Each occupied source pad of the main columns spreads across the up to four pads its scaled position straddles,
/// blended by `draw_square`. @p out starts black, sidebar included.
///
/// @param from          The destination's image.
/// @param explodedness  Q16, 0..65536: 0 is the clip's pad, 65536 the view.
/// @param x_start_big   Q16.16: the clip pad's column.
/// @param x_width_big   Q16.16: how many columns the clip's pad spans.
/// @param y_origin_big  Q16.16: the clip pad's row.
/// @param out           A Deluge-shaped grid (`kDelugeGrid`).
void explode_margined(const MarginedImage& from, int32_t explodedness, int32_t x_start_big, int32_t x_width_big,
                      int32_t y_origin_big, PadGrid& out);

/// @brief The most rows a clip collapse moves: a margined image's.
inline constexpr size_t kClipCollapseRows = kMarginedRows;

/// @brief What a clip's expand or collapse reads beside the image it moves.
struct ClipCollapse {
	/// Per moving row, the screen row it sits at when expanded; row `i` draws `from`'s row `i`.
	std::array<int16_t, kClipCollapseRows> row_from{};
	/// Per moving row, the screen row it collapses to (the clip's session row; may be off the screen).
	std::array<int16_t, kClipCollapseRows> row_to{};
	/// How many rows move.
	uint8_t rows = 0;
	/// True while the clip's view expands out of session; false while it collapses into it.
	bool expanding = false;
	/// The clip's session mute pad, which the mute column becomes.
	Color mute_colour{};
	/// Set when the keyboard's sidebar morphs: the session section pad its second column becomes.
	std::optional<Color> keyboard_section_colour;
	/// The first main column past the clip's end; that column and those after it grey out.
	int32_t grey_start = 16;
	/// Bit x set: main column x holds no time under triplets, and greys out.
	uint32_t undefined_cols = 0;
};

/// @brief A clip's view collapsing into its session row, or expanding out of it.
///
/// Every moving row slides toward its `row_to`, its two straddled rows blended by `draw_square`. The columns past the
/// clip's end and the undefined ones grey out across the rows the collapse still covers; the mute column takes on
/// the session mute colour, the audition column fades, and a keyboard's sidebar morphs into the session colours as
/// its rows near the clip's row.
///
/// @param from     The clip view's image; row `i` is moving row `i`.
/// @param c        What the collapse reads beside it.
/// @param progress Q16 expandedness, 0..65536: 65536 is the clip's view, 0 its session row.
/// @param out      A Deluge-shaped grid (`kDelugeGrid`); starts black.
void clip_collapse(const MarginedImage& from, const ClipCollapse& c, int32_t progress, PadGrid& out);

} // namespace deluge::ui::gfx::grid
