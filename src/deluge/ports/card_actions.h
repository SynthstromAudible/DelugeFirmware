#pragma once

/// @file
/// @brief The host's CardActions, built in `deluge/ports/card_actions.cpp`.

namespace deluge::ui::scenes::bind {
class CardActions;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's CardActions: the card's file actions, each the legacy step it names.
[[nodiscard]] deluge::ui::scenes::bind::CardActions& card_actions();

} // namespace deluge::ports
