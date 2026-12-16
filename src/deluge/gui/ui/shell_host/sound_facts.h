#pragma once

/// @file
/// @brief The host's SoundFacts, built in `shell_host/sound_facts.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class SoundFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's SoundFacts.
[[nodiscard]] const deluge::ui::scenes::bind::SoundFacts& sound_facts();

} // namespace deluge::gui::shell_host
