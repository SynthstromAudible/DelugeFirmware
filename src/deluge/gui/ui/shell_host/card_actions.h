#pragma once

/// @file
/// @brief The host's CardActions, built in `shell_host/card_actions.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class CardActions;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's CardActions: the card's file actions, each the legacy step it names.
[[nodiscard]] deluge::ui::scenes::bind::CardActions& card_actions();

} // namespace deluge::gui::shell_host
