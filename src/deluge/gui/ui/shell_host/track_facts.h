#pragma once

/// @file
/// @brief The host's TrackFacts, built in `shell_host/track_facts.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class TrackFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's TrackFacts.
[[nodiscard]] const deluge::ui::scenes::bind::TrackFacts& track_facts();

} // namespace deluge::gui::shell_host
