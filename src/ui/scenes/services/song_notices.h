#pragma once

/// @file
/// @brief The popups a song-level edit raises when it refuses.

#include "base/notify/notice_queue.h"
import deluge.ui.l10n.id;

import std.compat;

namespace deluge::ui::scenes::services {

/// @brief A song transpose that moved nothing says why: the song has no scale-mode clip.
inline void cant_transpose() {
	base::notify::notice_string(std::to_underlying(l10n::TextId::CantTranspose));
}

} // namespace deluge::ui::scenes::services
