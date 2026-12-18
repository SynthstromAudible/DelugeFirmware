#pragma once

/// @file
/// @brief The host's `TrackAudition`: a track auditioned from its arrangement row, by its id. The arranger's audition
///        pad and its landings call the same functions, so each has one copy.

import std.compat;

namespace deluge::project {
enum class TrackId : uint32_t;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class TrackAudition;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief A track's audition from its arrangement row (`shell_host/track_audition.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::TrackAudition& track_audition();

/// @name The arranger's audition pad, through `track_audition()`
/// @{

void begin_track_audition(project::TrackId track);

void end_track_audition(project::TrackId track);

/// @brief @p track's audition note ended even while the song plays: the playback has begun under a held audition pad.
void end_track_audition_even_while_playing(project::TrackId track);

void point_knobs_at_track(project::TrackId track);

/// @}

} // namespace deluge::gui::shell_host
