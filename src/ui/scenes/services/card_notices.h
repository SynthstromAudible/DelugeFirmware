#pragma once

/// @file
/// @brief The popups a card file action's end raises.

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "ui/scenes/bind/ports/card_actions.h"

import std.compat;

namespace deluge::ui::scenes::services {

/// @brief `main`'s popup for a file deletion's end: "FILE DELETED", or "ERROR DELETING FILE"; nothing for a file that
///        was not on the card.
inline void show_file_delete(bind::FileDeleteOutcome outcome) {
	switch (outcome) {
	case bind::FileDeleteOutcome::Removed:
		base::notify::notice_string(static_cast<uint16_t>(std::to_underlying(l10n::String::STRING_FOR_FILE_DELETED)),
		                            base::notify::Notice::Kind::Text, 0);
		break;
	case bind::FileDeleteOutcome::Missing:
		break;
	case bind::FileDeleteOutcome::Failed:
		base::notify::notice_string(
		    static_cast<uint16_t>(std::to_underlying(l10n::String::STRING_FOR_ERROR_DELETING_FILE)),
		    base::notify::Notice::Kind::Text, 0);
		break;
	}
}

} // namespace deluge::ui::scenes::services
