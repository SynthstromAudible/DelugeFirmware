#pragma once

/// @file
/// @brief The host's CardFacts, built in `shell_host/card_facts.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class CardFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's CardFacts.
[[nodiscard]] const deluge::ui::scenes::bind::CardFacts& card_facts();

} // namespace deluge::gui::shell_host
