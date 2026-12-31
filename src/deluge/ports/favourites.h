#pragma once

/// @file
/// @brief The host's Favourites, built in `deluge/ports/favourites.cpp`.

namespace deluge::ui::scenes::bind {
class Favourites;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's Favourites: the bank `favouritesManager` holds, which the legacy browsers show too.
[[nodiscard]] deluge::ui::scenes::bind::Favourites& favourites();

} // namespace deluge::ports
