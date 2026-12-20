#pragma once
/// @file
/// @brief Whether the shell plays a clip transition, for the pad driver, which needs nothing else of the transitions
///        (`clip_view_transitions.h`).

namespace deluge::gui {

/// @return Whether the shell is playing a clip transition (or the fade after it): the pad driver's greyout stands
///         aside while it does.
[[nodiscard]] bool clip_transition_running();

} // namespace deluge::gui
