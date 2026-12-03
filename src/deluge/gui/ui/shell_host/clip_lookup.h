#pragma once

/// @file
/// @brief The song's clip a host function's address names, the one lookup every port host shares.

#include "model/clip/clip.h"
#include "model/song/song.h"
#include "project/clip_address.h"

namespace deluge::gui::shell_host {

/// @return The song's clip @p address names; null with no song or no such clip.
[[nodiscard]] inline ::Clip* clip_at(project::ClipAddress address) {
	return currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
}

/// @return The current clip when @p address names it, else null: the clip the clip views show, which the clip-screen
///         commands and row edits act on.
[[nodiscard]] inline ::Clip* current_clip_at(project::ClipAddress address) {
	::Clip* current = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
	return current != nullptr && current->id() == address.clip_id ? current : nullptr;
}

} // namespace deluge::gui::shell_host
