#pragma once

/// @file
/// @brief The clips' row colours as the device follows them: the hook that tells a connected controller (Lumi Keys)
///        the current clip's colours.

import std.compat;

namespace deluge::model {

/// @brief The current clip's row colours changed: the device hook that follows a colour change fires once (a Lumi
///        Keys takes the bottom row's colour). The drain of `Dirty::RowColours` calls it.
/// @param colours_follow_clip Whether the controllers' colours follow the current clip right now (the UI's answer).
void row_colours_changed(bool colours_follow_clip);

/// @brief How many times the hook has fired since the process started, for a spec.
[[nodiscard]] uint32_t row_colour_hook_count();

} // namespace deluge::model
