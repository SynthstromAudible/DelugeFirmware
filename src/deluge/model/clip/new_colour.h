#pragma once

/// @file
/// @brief The colour a new clip takes: `project::colour_offset_for` under the song's colour seed, keyed by the
///        clip's id, so the same seed gives the same colour whatever random draws came before.

#include <cstdint>

class Clip;
class Song;

/// @brief The colour offset a new @p clip of @p song takes.
[[nodiscard]] int16_t new_clip_colour(const Song& song, const Clip& clip);
