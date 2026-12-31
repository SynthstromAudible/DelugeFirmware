#pragma once

/// @file
/// @brief What the performance view leaves to the session or arranger beneath it, run as `PerformanceView`'s arms run
///        it; its transitions out deferred to `dispatchPerformanceRootOpens`, after the scene's turn. The sidebar, its
///        pads and the select and vertical turns are the session's or arranger's scene's own.

#include "plugin/types/param.h"

import std.compat;

namespace deluge::ui::scenes::bind {
class PerformanceRoot;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The session or arranger under the performance view (`deluge/ports/performance_root.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::PerformanceRoot& performance_root();

/// @brief Apply the transition the performance view asked for this turn, after the scene's turn.
void dispatchPerformanceRootOpens();

/// @brief An outside write to the song's @p param at @p knob_pos (a gold knob, a learned or MIDI-follow knob) while
///        the performance view is the root: the scene's `showing_param`, the shell asked to redraw (the display may
///        have changed outside any event). Nothing, and false, under any other root.
/// @return Whether the view shows the param itself (the caller then shows no popup of its own).
bool performance_shows_param(deluge::plugin::ParamId param, int32_t knob_pos);

/// @brief The performance view is opened by KEYBOARD going down now, in the session, arranger or automation view: its
///        release after the hold time goes back (the peek; main's `timeKeyboardShortcutPress`).
void performance_opened_by_keyboard();

} // namespace deluge::ports
