#pragma once

/// @file
/// @brief The host's AudioFacts, built in `shell_host/audio_facts.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class AudioFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's AudioFacts.
[[nodiscard]] const deluge::ui::scenes::bind::AudioFacts& audio_facts();

} // namespace deluge::gui::shell_host
