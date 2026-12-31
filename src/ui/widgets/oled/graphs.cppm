export module deluge.ui.widgets.oled.graphs;
import std.compat;
export import deluge.ui.widgets.oled.frame;
import deluge.ui.gfx.oled.geometry;

/// @file
/// @brief The graphs family: an engine's routing drawn as a graph. The Wavetable FM grid of who modulates whom, op
///        boxes for the classic FM and DX7 engines with their levels and links, the Body resonator's delay lines as
///        rails, and an arrow for a chain. Pure layout: every value comes from an engine's drawing function.

export namespace deluge::ui::widgets::oled {

/// @brief Six operators' routing: who modulates whom and how deep, and what each sends to the mix.
struct OpGrid {
	std::array<float, 36> depth; ///< `depth[6 * from + to]`, 0..1 (clamped); the diagonal is feedback.
	std::array<float, 6> output; ///< Each op's level into the mix, 0..1 (clamped).
	uint8_t carriers;            ///< A bit per op (bit k for op k + 1): set if it is heard.
};

/// @brief The grid: a row per modulating op, a column per op it modulates, on an 11×5 pitch. An empty cell is a dot, a
///        depth a bar inside the cell, the diagonal (feedback) boxed. Right of a vertical rule, each carrier's output
///        as an amount line; a modulator gets a short dotted stub.
/// @param f    the frame to draw into
/// @param body the area, frame-local; the grid takes its first 30 rows
/// @param g    the routing
void op_grid(OledFrame& f, gfx::oled::Rect body, const OpGrid& g);

/// @brief One operator's box.
struct OpBox {
	int8_t col;     ///< Its column, 0 at the left; the columns share the body's width evenly.
	int8_t row;     ///< Its row, 0 at the top (modulators), the last at the bottom (carriers).
	uint8_t number; ///< The op's number, one digit.
	float level;    ///< How loud it is now, 0..1 (clamped): the box's fill, rising from the bottom.
	bool carrier;   ///< Heard: underlined one row below the box.
};

/// @brief One modulation route, between two of `OpBoxes::boxes`.
struct OpLink {
	uint8_t from; ///< The modulator's index.
	uint8_t to;   ///< The modulated op's index.
};

/// @brief Operators as boxes with their routes.
struct OpBoxes {
	std::span<const OpBox> boxes;
	std::span<const OpLink> links;
	int8_t feedback = -1; ///< The index of the box that feeds back, a loop at its top right; < 0 none.
};

/// @brief Operators as 11×10 boxes: the number drawn first and the level's fill inverted over it (so it reads at any
///        level), a carrier underlined, each link a line from modulator to modulated, the feedback op a loop.
/// @param f    the frame to draw into
/// @param body the area, frame-local
/// @param o    the boxes, links and feedback
void op_boxes(OledFrame& f, gfx::oled::Rect body, const OpBoxes& o);

/// @brief The Body resonator's four delay lines now.
struct DelayRails {
	std::array<float, 4> length; ///< Each line's delay, 0..1 of the longest (clamped).
	std::array<float, 4> pulse;  ///< Where the circulating pulse is along each, 0..1 (clamped).
	std::array<float, 4> energy; ///< How much is left in each, 0..1 (clamped).
};

/// @brief Four dotted rails 7 rows apart, each as long as its delay with an end tick, and on each a solid pulse 6
///        wide at its place, as tall as its energy (1 to 5 rows).
/// @param f    the frame to draw into
/// @param body the area, frame-local
/// @param d    the four lines
void delay_rails(OledFrame& f, gfx::oled::Rect body, const DelayRails& d);

/// @brief A vertical from @p y0 to @p y1 with a 3-pixel head at @p y1: one stage feeding the next.
/// @param f  the frame to draw into
/// @param x  the column
/// @param y0 the tail's row
/// @param y1 the head's row
void chain_arrow(OledFrame& f, int32_t x, int32_t y0, int32_t y1);

} // namespace deluge::ui::widgets::oled
