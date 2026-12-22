#pragma once

/// @file
/// @brief The popups a song-level edit raises when it refuses.

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"

import std.compat;

namespace deluge::ui::scenes::services {

/// @brief A song transpose that moved nothing says why: the song has no scale-mode clip.
inline void cant_transpose() {
	base::notify::notice_string(std::to_underlying(l10n::String::STRING_FOR_CANT_TRANSPOSE));
}

} // namespace deluge::ui::scenes::services
