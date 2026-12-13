#pragma once

/// @file
/// @brief What the shell host's note, row and clip edits still ask of the instrument clip view's code: the clip
///        screen's row scroll and timeline animations, the menu note editors' entries.
///
/// Each is a free function forwarding to the instrument clip view's member of the same job, with that member's
/// parameters, so the edits name no view.

#include "definitions_cxx.hpp"

#include <cstdint>
#include <optional>

namespace deluge::gui::views {

/// @name The rows and the timeline
/// @{
/// @brief The clip screen's rows scrolled by @p rows as the vertical encoder scrolls them, the held auditions and a
///        kit's selected drum following.
ActionResult clip_scroll_rows(int32_t rows);
/// @brief The clip screen scrolled right, animated as the encoder's own scrolls, to show the end of @p length ticks,
///        unless it already shows it or lies past it. @return Whether it scrolls.
bool clip_scroll_right_to_end(int32_t length);
/// @brief The clip screen scrolled a screen left, animated, when it starts at or past @p length ticks.
/// @return Whether it scrolls.
bool clip_scroll_left_if_past_end(int32_t length);
/// @brief The clip screen zoomed out to show the whole clip, or only in (@p in_only) when it shows more.
/// @return Whether it zoomed.
bool clip_zoom_to_max(bool in_only = false);
/// @brief The clip screen's zoom level on the display.
void clip_display_zoom_level();
/// @}

/// @name The menu note editors
/// @{
/// @brief SELECT with notes held: the note editor on the left-most held note, or legacy's "Select Note".
/// @return Whether the editor opened.
bool clip_enter_note_editor();
/// @brief SELECT with one row auditioned: the note-row editor on it, or legacy's refusal popup.
/// @return Whether the editor opened.
bool clip_enter_note_row_editor();
/// @}

} // namespace deluge::gui::views
