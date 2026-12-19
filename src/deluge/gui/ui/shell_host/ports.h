#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"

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

/// @return A run serial no write has had before.
[[nodiscard]] uint64_t next_setting_run();

/// @brief The run a setting write of @p id belongs to: the last write's, when it was of the same @p id, else a new one.
/// A run of writes of one setting is one undo step; a write of another starts the next.
/// @param id What the write is of (its owner and path), equality-comparable.
template <class Id>
[[nodiscard]] uint64_t setting_run(const Id& id) {
	static std::optional<Id> last;
	static uint64_t serial = 0;
	if (!last || !(*last == id)) {
		last = id;
		serial = next_setting_run();
	}
	return serial;
}

/// @brief Applies @p edit, a setting write, in @p ctx: with a menu up (a UI over the root view) as an undo step, a run
/// of writes of one setting (@p run, from setting_run()) joining the step the run's first opened; else unrecorded, as a
/// knob's push or a root view's own write is.
/// @return The edit's error.
[[nodiscard]] Error setting_apply(edits::Context& ctx, edits::Edit& edit, uint64_t run);

/// @brief setting_apply() on the current song.
/// @return Whether it applied.
[[nodiscard]] bool setting_applied(edits::Edit& edit, uint64_t run);

} // namespace deluge::gui::shell_host
