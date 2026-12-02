#pragma once

/// @file
/// @brief What the session's clip menus do beyond the model's edits: Convert to Audio, with the session's own
///        follow-up (the new clip takes the knobs, its track's name shows).

#include "project/clip_address.h"

namespace deluge::ui::scenes::bind {

/// @brief The session's clip menus' actions. The app runs them on the session; a spec records them.
class SessionMenus {
public:
	virtual ~SessionMenus() = default;
	/// @brief An empty instrument clip, alone on its track, replaced by an audio clip.
	virtual void convert_to_audio(project::ClipAddress clip) = 0;
};

} // namespace deluge::ui::scenes::bind
