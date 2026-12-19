#pragma once

/// @file
/// @brief The popups a clip screen's arms raise, from what the clip screen port says they did: what CLEAR cleared,
///        the CC a gold knob's selection landed on, and a pattern browser refused.

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "ui/scenes/bind/ports/clip_screen.h"

import std.compat;

namespace deluge::ui::scenes::services {

namespace detail {
inline void clip_popup(l10n::String text) {
	(void)base::notify::notice_popup(static_cast<uint16_t>(std::to_underlying(text)), 0, false);
}
} // namespace detail

/// @brief What CLEAR cleared: the notes alone, or the clip.
inline void show_clip_cleared(bind::ClearedWhat what) {
	detail::clip_popup(what == bind::ClearedWhat::Notes ? l10n::String::STRING_FOR_NOTES_CLEARED
	                                                    : l10n::String::STRING_FOR_CLIP_CLEARED);
}

/// @brief A gold knob's CC selection turn: the CC's name, "(automated)" under it where the clip automates it, in the
///        popup's 30 characters; or that no unused CC is left.
inline void show_midi_cc(const bind::MidiCcTurn& turn) {
	if (!turn.has_value()) {
		detail::clip_popup(l10n::String::STRING_FOR_NO_FURTHER_UNUSED_MIDI_PARAMS);
		return;
	}
	if (!turn->has_value()) {
		return;
	}
	constexpr size_t kPopupChars = 30;
	std::string text = (*turn)->name;
	if ((*turn)->automated) {
		text += "\n(automated)";
	}
	if (text.size() > kPopupChars) {
		text.resize(kPopupChars);
	}
	(void)base::notify::notice_popup(text, 0, true);
}

/// @brief A pattern browser's opening: the popup for a kit with no drum selected, if it was refused.
inline void show_pattern_refusal(const std::expected<bool, bind::PatternRefusal>& opened) {
	if (!opened.has_value()) {
		detail::clip_popup(l10n::String::STRING_FOR_PATTERN_NODRUM);
	}
}

} // namespace deluge::ui::scenes::services
