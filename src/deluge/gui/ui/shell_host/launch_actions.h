#pragma once

/// @file
/// @brief The host's `LaunchActions`: the session playback mode's launch, solo, record-arm and section actions, which
///        legacy's session, arranger and clip views' status and section pads reach here too, so each has one copy;
///        and an arrangement track's mute, solo and record arm, which the arranger's own status pads reach here.

#include <cstdint>

namespace deluge::project {
enum class TrackId : uint32_t;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class LaunchActions;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The session's launch actions (`shell_host/launch_actions.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::LaunchActions& launch_actions();

/// @name The arranger's status-pad arms, through `launch_actions()`' track members
/// @{

/// @brief @p track's arrangement mute toggled (a soloing track unsoloed instead).
/// @return Whether every status pad redraws: the song's soloing ended.
bool mute_track_in_arrangement(project::TrackId track);

/// @brief @p track's arrangement solo toggled.
/// @return Whether every status pad redraws: the song's soloing began or ended.
bool solo_track_in_arrangement(project::TrackId track);

/// @brief @p track's record arm toggled.
void arm_track(project::TrackId track);

/// @}

} // namespace deluge::gui::shell_host
