#pragma once

/// @file
/// @brief The host's `SessionEdits` and `SessionMenus` over the session model's edits
/// (`model/session/session_model.h`).

#include <cstdint>

namespace deluge::ui::scenes::bind {
class SessionEdits;
class SessionMenus;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The session's clip menus' actions (`shell_host/session_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::SessionMenus& session_menus();

/// @brief The session's clip edits (`shell_host/session_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::SessionEdits& session_edits();

/// @brief The song's affect-entire flipped, the knobs on the song (`SessionEdits::toggle_affect_entire`).
void toggle_affect_entire();

} // namespace deluge::gui::shell_host
