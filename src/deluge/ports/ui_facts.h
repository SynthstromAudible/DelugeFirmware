#pragma once

/// @file
/// @brief The host's UiFacts, built in `deluge/ports/ui_facts.cpp`.

namespace deluge::ui::scenes::bind {
class UiFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's UiFacts.
[[nodiscard]] const deluge::ui::scenes::bind::UiFacts& ui_facts();

} // namespace deluge::ports
