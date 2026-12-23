#pragma once

/// @file
/// @brief The host's AudioFacts, built in `deluge/ports/audio_facts.cpp`.

namespace deluge::ui::scenes::bind {
class AudioFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's AudioFacts.
[[nodiscard]] const deluge::ui::scenes::bind::AudioFacts& audio_facts();

} // namespace deluge::ports
