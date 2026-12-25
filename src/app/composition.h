#pragma once

/// @file
/// @brief The firmware's one `App`, and its composition at boot.

#include "app/app.h"

namespace deluge::app {

/// @brief The firmware's one `App`, over the legacy shell runtime's shell; the legacy UI reaches its services here.
[[nodiscard]] App& legacy_app();

/// @brief Compose the application at boot, after `setupBlankSong()`: the services read the song, and the scenes and
///        the shell are handed the ones they act through.
void compose();

} // namespace deluge::app
