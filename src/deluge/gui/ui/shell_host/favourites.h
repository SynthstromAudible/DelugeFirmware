#pragma once

/// @file
/// @brief The host's Favourites, built in `shell_host/favourites.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class Favourites;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's Favourites: the bank `favouritesManager` holds, which the legacy browsers show too.
[[nodiscard]] deluge::ui::scenes::bind::Favourites& favourites();

} // namespace deluge::gui::shell_host
