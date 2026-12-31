export module deluge.ui.widgets.grid.row_blink;
import std.compat;
import deluge.ui.gfx.color;
export import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::widgets::grid {

/// @brief The edited row's audition pad while a note-row editor is open, on the flash's on phase: the row colour's
///        blur colour (`Color::for_blur()`).
///
/// The off phase is the pad's normal drawing, which is the caller's (black on a non-root scale row, the row colour on
/// the root row, a tint for a kit's selected drum), so this paints nothing then: the caller draws the normal pad first
/// and this overpaints it while the flash is on. Channels are 8-bit (0..255), not a Q-format.
///
/// @param f The frame to paint into.
/// @param x The pad's column, in frame coordinates.
/// @param y The pad's row, in frame coordinates.
/// @param row_colour The row's colour, before the blur.
/// @param flash_on The blink's current phase; false leaves the pad as it is.
void row_blink(GridFrame& f, int32_t x, int32_t y, gfx::Color row_colour, bool flash_on);

} // namespace deluge::ui::widgets::grid
