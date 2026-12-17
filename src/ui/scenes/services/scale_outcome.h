#pragma once

/// @file
/// @brief What a clip screen's scale command did, shown: the instrument clip and automation scenes show it the same.

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_screen.h"

import std.compat;

namespace deluge::ui::scenes::services {

/// @brief Shows @p outcome: CAN'T ENTER SCALE for a refusal, the key through @p screen, then "USER" for a learned
///        scale, each over the one before.
inline void show_scale_outcome(const bind::ScaleOutcome& outcome, bind::ClipScreen* screen) {
	if (outcome.refused) {
		base::notify::notice_string(static_cast<uint16_t>(l10n::String::STRING_FOR_CANT_ENTER_SCALE));
	}
	if (outcome.key && screen != nullptr) {
		screen->show_key();
	}
	if (outcome.user) {
		base::notify::notice_text("USER");
	}
}

} // namespace deluge::ui::scenes::services
