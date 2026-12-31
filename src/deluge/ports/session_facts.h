#pragma once

/// @file
/// @brief The host's `SessionFacts`: the session clips, the grid's tracks, the sections and the resting screen, read
///        from the song and the transport as legacy's session view reads them.

namespace deluge::ui::scenes::bind {
class SessionFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The session view's reads (`deluge/ports/session_facts.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::SessionFacts& session_facts();

} // namespace deluge::ports
