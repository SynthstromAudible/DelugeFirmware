#pragma once

/// @file
/// @brief The host's TrackFacts, built in `deluge/ports/track_facts.cpp`.

namespace deluge::ui::scenes::bind {
class TrackFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's TrackFacts.
[[nodiscard]] const deluge::ui::scenes::bind::TrackFacts& track_facts();

} // namespace deluge::ports
