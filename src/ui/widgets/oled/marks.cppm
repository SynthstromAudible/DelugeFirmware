export module deluge.ui.widgets.oled.marks;
import std.compat;
export import deluge.ui.widgets.oled.frame;
import deluge.ui.gfx.oled.geometry;

/// @file
/// @brief The marks family: small marks over or beside a drawing. Where each sounding voice is in its sample, a
///        resonator's modes as lines at their frequency ratios, and the house's 5×5 handle.

export namespace deluge::ui::widgets::oled {

/// @brief Where each voice is: a vertical per voice across @p body, each in a 3-column clear, the newest solid and
///        the rest dotted.
/// @param f         the frame to draw into
/// @param body      the area, frame-local
/// @param positions 0..1 across (clamped), `positions[0]` the newest; a NaN is left out
void voice_marks(OledFrame& f, gfx::oled::Rect body, std::span<const float> positions);

/// @brief One mode of a resonator.
struct ModeLine {
	float ratio; ///< Its frequency over the fundamental's, > 0.
	float level; ///< How loud it is now, 0..1 (clamped).
};

/// @brief A resonator's modes: a dotted floor on the body's last row, and each mode a vertical at its ratio on a log
///        scale from the lowest ratio to the highest, as tall as its level (the body less two rows at 1). A mode at
///        level 0 (or NaN) is one pixel on the floor; a NaN or non-positive ratio is left out.
/// @param f     the frame to draw into
/// @param body  the area, frame-local
/// @param modes the modes, any order
void mode_lines(OledFrame& f, gfx::oled::Rect body, std::span<const ModeLine> modes);

/// @brief The house's handle: a 5×5 square centred on (@p x, @p y), cleared first; filled when it is the live one.
/// @param f      the frame to draw into
/// @param x      the centre column
/// @param y      the centre row
/// @param filled solid, rather than hollow
void handle(OledFrame& f, int32_t x, int32_t y, bool filled);

} // namespace deluge::ui::widgets::oled
