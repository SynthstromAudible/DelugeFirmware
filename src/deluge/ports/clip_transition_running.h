#pragma once

import std.compat;

/// @file
/// @brief Whether the shell plays a clip transition and what it holds, for the pad driver and the gates, which need
///        nothing else of the transitions (`clip_view_transitions.h`).

namespace deluge::gui {

/// @brief What a clip view's transition holds the UI for: its movement (a clip exploding into its view or imploding
///        back, a row expanding or collapsing), then the fade after it.
enum class ClipTransitionHold : uint8_t {
	None,
	Explode,
	Implode,
	Fade,
	InstrumentClipExpanding,
	InstrumentClipCollapsing,
	AudioClipExpanding,
	AudioClipCollapsing,
};

/// @return Whether the shell is playing a clip transition (or the fade after it): the pad driver's greyout stands
///         aside while it does.
[[nodiscard]] bool clip_transition_running();

/// @return Whether a clip view's transition holds the UI: from its start until it lands, its fade included.
[[nodiscard]] bool clip_transition_holds();

/// @return Whether a transition's movement holds the UI: its fade not yet begun.
[[nodiscard]] bool clip_transition_moving();

/// @return Whether a transition's fade holds the UI.
[[nodiscard]] bool clip_transition_fading();

/// @return What the transition holds the UI for, for the pad driver and the root views, which tell its kinds apart.
[[nodiscard]] ClipTransitionHold clip_transition_hold();

/// @brief The transition's hold ended, its tween finishing as it lands; nothing while none holds.
void end_clip_transition_hold();

} // namespace deluge::gui
