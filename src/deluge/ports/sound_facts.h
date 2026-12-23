#pragma once

/// @file
/// @brief The host's SoundFacts, built in `deluge/ports/sound_facts.cpp`.

namespace deluge::ui::scenes::bind {
class SoundFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's SoundFacts.
[[nodiscard]] const deluge::ui::scenes::bind::SoundFacts& sound_facts();

} // namespace deluge::ports
