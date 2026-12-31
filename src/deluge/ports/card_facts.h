#pragma once

/// @file
/// @brief The host's CardFacts, built in `deluge/ports/card_facts.cpp`.

namespace deluge::ui::scenes::bind {
class CardFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's CardFacts.
[[nodiscard]] const deluge::ui::scenes::bind::CardFacts& card_facts();

} // namespace deluge::ports
