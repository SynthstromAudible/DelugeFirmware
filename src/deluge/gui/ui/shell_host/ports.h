#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_step.h"

import std.compat;

/// @file
/// @brief The shell host's entry points that `shell_host/ports.cpp` defines.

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

/// @brief Applies @p edit to the current song as the undo step @p opening opens or joins, its undo the versions of the
/// records it writes.
/// @return Whether it applied.
[[nodiscard]] bool applied(edits::Edit& edit, edits::StepOpening opening);

using edits::setting_run;

/// @brief Applies @p edit, a user's setting write (a menu's turn, a knob's push), in @p ctx as an undo step: a run of
/// writes of one setting (@p run, from setting_run()) joins the step the run's first opened. A write that changes no
/// record a step holds (a setting the history does not hold yet) opens none.
/// @return The edit's error.
[[nodiscard]] Error setting_apply(edits::Context& ctx, edits::Edit& edit, uint64_t run);

/// @brief setting_apply() on the current song.
/// @return Whether it applied.
[[nodiscard]] bool setting_applied(edits::Edit& edit, uint64_t run);

} // namespace deluge::gui::shell_host
