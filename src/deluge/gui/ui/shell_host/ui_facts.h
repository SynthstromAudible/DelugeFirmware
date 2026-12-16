#pragma once

/// @file
/// @brief The host's UiFacts, built in `shell_host/ui_facts.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class UiFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's UiFacts.
[[nodiscard]] const deluge::ui::scenes::bind::UiFacts& ui_facts();

} // namespace deluge::gui::shell_host
