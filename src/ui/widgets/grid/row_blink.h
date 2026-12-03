#pragma once
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/grid/frame.h"

#include <cstdint>

namespace deluge::ui::widgets::grid {

/// @brief The edited row's audition pad while a note-row editor is open: its audition colour on the flash's on phase,
///        black on its off phase.
///
/// Channels are 8-bit (0..255), not a Q-format.
///
/// @param audition The pad's audition colour.
/// @param flash_on The blink's current phase.
/// @return @p audition, or black.
[[nodiscard]] RGB row_blink_colour(RGB audition, bool flash_on);

/// @brief Paint the blinking audition pad at (@p x, @p y) and nothing else.
///
/// @param f The frame to paint into.
/// @param x The pad's column, in frame coordinates.
/// @param y The pad's row, in frame coordinates.
/// @param audition The pad's audition colour.
/// @param flash_on The blink's current phase.
void row_blink(GridFrame& f, int32_t x, int32_t y, RGB audition, bool flash_on);

} // namespace deluge::ui::widgets::grid
