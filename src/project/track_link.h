#pragma once

/// @file
/// @brief Track Link: whether a track's controls edit its baselines, every clip following.

#include "project/param_address.h"

namespace deluge::project {

class Song;

/// @brief Whether Track Link is on for the track a baseline owner belongs to.
/// @param song  The song.
/// @param owner A baseline owner: a track's instrument, a kit's row (its kit's flag), a clip (its track's) or the song.
/// @return The track's flag; false for the song, which has no Track Link, and for an owner no track holds.
[[nodiscard]] bool track_link(const Song& song, const OwnerId& owner);

} // namespace deluge::project
