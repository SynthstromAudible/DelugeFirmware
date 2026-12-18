#pragma once

/// @file
/// @brief The host's `ArrangementScroll`: the song's arrangement navigation and follow mode, written through the same
///        functions by every writer, so each write has one copy.

import std.compat;

namespace deluge::ui::scenes::bind {
class ArrangementScroll;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The arrangement's navigation and follow mode, written (`shell_host/arrangement_scroll.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ArrangementScroll& arrangement_scroll();

/// @name The arrangement's navigation and follow mode as legacy writes them, through `arrangement_scroll()`
/// @{

/// @brief The arrangement scrolled to @p x_scroll ticks, zoomed to @p x_zoom ticks a column and scrolled vertically to
///        @p y_scroll.
void set_arrangement_navigation(int32_t x_scroll, uint32_t x_zoom, int32_t y_scroll);

/// @brief The arrangement's follow mode set to @p on, its LED lit to match; on, the screen follows the cursor now
///        when the cursor is on it, off, it stops following.
void set_arrangement_follow_mode(bool on);

/// @}

} // namespace deluge::gui::shell_host
