#pragma once

/// @file
/// @brief A clip view's answer to `Dirty::CurrentClip`: the song's current clip was handed to another (a kit swap's
///        copy, or its undo's original), so the view open on the one it left opens on it.

#include "project/clip_address.h"
#include "project/song.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_facts.h"

import std.compat;

namespace deluge::ui::scenes {

/// @brief Opens @p scene on the song's current clip when it shows another. A scene with no session port or no model
///        stays as it is.
/// @param scene A clip view: `clip()` is what it shows, `open(clip, model)` shows another.
/// @return Whether @p scene opened on another clip.
template <class ClipScene>
bool follow_current_clip(ClipScene& scene, const bind::Ports* ports, const project::Song* model) {
	if (ports == nullptr || ports->session == nullptr || model == nullptr) {
		return false;
	}
	const std::optional<project::ClipAddress> current = ports->session->current_clip();
	if (current == scene.clip()) {
		return false;
	}
	scene.open(current, model);
	return true;
}

} // namespace deluge::ui::scenes
