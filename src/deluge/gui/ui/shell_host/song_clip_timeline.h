#pragma once

/// @file
/// @brief The song's clip navigation as a timeline: the window every clip grid's columns are measured against, for the
///        code outside the clip views that needs a column's ticks (a row's square info, the transitions' grey-out and
///        time window), and the zoom a clip's arrival makes.

#include "ui/scenes/timeline/timeline.h"

namespace deluge::gui::shell_host {

/// @brief The song's clip navigation as a `TimelineState`: its scroll, zoom and triplets, triplets supported.
[[nodiscard]] deluge::ui::scenes::timeline::TimelineState song_clip_timeline();

/// @brief Zooms the clip navigation to the current clip's limit if that is further in (or to it either way, when
///        @p in_only is false), sliding the grid there as a transition's end does.
/// @return True when the zoom changed.
bool clip_arrival_zoom(bool in_only);

} // namespace deluge::gui::shell_host
