#pragma once

/// @file
/// @brief The shell host's entry points that `shell_host/ports.cpp` defines.

#include <cstdint>

namespace deluge::edits {
class Edit;
class ReversibleEdit;
struct StepOpening;
} // namespace deluge::edits

namespace deluge::gui::shell_host {

/// @brief Give the overlays, the slicer and the audio clip scene the app's ports they read. Idempotent; the boot and
///        every guest open call it.
void install_scene_ports();

/// @brief Apply @p edit to the current song: the one way the write ports apply an Edit.
/// @param edit The edit. The caller has checked that a song is loaded.
/// @return Whether the edit applied (`Error::NONE`).
[[nodiscard]] bool applied(edits::Edit& edit);

/// @brief Applies @p edit to the current song in the step @p opening opens or joins.
/// @return Whether it applied.
[[nodiscard]] bool applied(edits::ReversibleEdit& edit, edits::StepOpening opening);

} // namespace deluge::gui::shell_host
