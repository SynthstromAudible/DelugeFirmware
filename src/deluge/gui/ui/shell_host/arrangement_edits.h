#pragma once

/// @file
/// @brief The host's `ArrangementEdits`: the arrangement's instance edits on the current song by track and instance
///        id, each through the instance Edits and filed as one undo step as `main` files the arranger's gesture, with
///        the arrangement's playback told of every span an edit changes.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class ArrangementEdits;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The arrangement's instance edits and time shifts, by track and instance id
///        (`shell_host/arrangement_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ArrangementEdits& arrangement_edits();

} // namespace deluge::gui::shell_host
