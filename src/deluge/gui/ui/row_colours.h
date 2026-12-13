#pragma once

/// @file
/// @brief The clips' row colours as the device follows them: the hook that tells a connected controller (Lumi Keys)
///        the current clip's colours, and legacy's per-pad-row colour cache.

#include <cstdint>

namespace deluge::gui::ui {

/// @brief The current clip's row colours changed: the device hook that follows a colour change fires once (a Lumi
///        Keys takes the bottom row's colour). The drain of `Dirty::RowColours` and legacy's cache refill call it.
void row_colours_changed();

/// @brief Legacy's per-pad-row colour cache filled again from the model, then the hook fired once. Gone at the switch,
///        with every call: the scenes draw colours from facts.
void refresh_legacy_row_colours();

/// @brief How many times the hook has fired since the process started, for a spec.
[[nodiscard]] uint32_t row_colour_hook_count();

} // namespace deluge::gui::ui
