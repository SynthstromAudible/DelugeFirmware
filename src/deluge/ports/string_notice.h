#pragma once

/// @file
/// @brief The UI raises its own words: a notice of an l10n string, which the shell resolves where it shows it. The
///        engine raises `base::notify::Message` codes instead (`util/notify.h`).

#include "base/notify/notice_queue.h"

import std.compat;
import deluge.ui.l10n.id;

namespace deluge::base::notify {

/// @brief Raise a notice carrying an l10n string id.
/// @param s The string to show.
/// @param k Notice kind (defaults to a popup).
/// @param popup_type Popup type to route it to; 0 = GENERAL.
inline void notice(deluge::ui::l10n::TextId s, Notice::Kind k = Notice::Kind::Text, uint8_t popup_type = 0) {
	notice_string(static_cast<uint16_t>(s), k, popup_type);
}

/// @brief Raise a popup of an l10n string; see the base `notice_popup`.
/// @param s          The string to show.
/// @param popup_type Popup type to route it to; 0 = GENERAL.
/// @param persistent Whether it stays until something takes it down.
/// @return Its token, for an owner that asks whether it is still up.
inline PopupToken notice_popup(deluge::ui::l10n::TextId s, uint8_t popup_type = 0, bool persistent = false) {
	return notice_popup(static_cast<uint16_t>(s), popup_type, persistent);
}

} // namespace deluge::base::notify
