#pragma once

/// @file
/// @brief The host's `SessionFacts`: the session clips, the grid's tracks, the sections and the resting screen, read
///        from the song and the transport as legacy's session view reads them.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class SessionFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The session view's reads (`shell_host/session_facts.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::SessionFacts& session_facts();

} // namespace deluge::gui::shell_host
