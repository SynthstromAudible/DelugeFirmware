#pragma once

/// @file
/// @brief What the performance view leaves to the session or arranger beneath it, run as `PerformanceView`'s arms run
///        it; its transitions out deferred to `dispatchPerformanceRootOpens`, after the scene's turn. The sidebar, its
///        pads and the select and vertical turns are the session's or arranger's scene's own.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class PerformanceRoot;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The session or arranger under the performance view (`shell_host/performance_root.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::PerformanceRoot& performance_root();

/// @brief Apply the transition the performance view asked for this turn, after the scene's turn.
void dispatchPerformanceRootOpens();

/// @brief The performance view's graphics routine: the session's or arranger's per-frame cues beneath it.
void performanceRootGraphicsRoutine();

} // namespace deluge::gui::shell_host
