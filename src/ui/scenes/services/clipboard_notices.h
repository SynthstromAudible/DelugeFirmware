#pragma once

/// @file
/// @brief The popups the clip views raise after a copy or paste, from what the clipboard port says it did.

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "ui/scenes/bind/ports/note_clipboard.h"

import std.compat;
import deluge.ui.l10n.id;

namespace deluge::ui::scenes::services {

/// @brief What was copied or pasted: a window of notes, a pattern file, or a knob's automation.
enum class ClipboardWhat : uint8_t { Notes, Pattern, Automation };

namespace detail {
inline void clipboard_popup(l10n::TextId text) {
	(void)base::notify::notice_popup(static_cast<uint16_t>(std::to_underlying(text)), 0, false);
}
inline void clipboard_out_of_memory() {
	base::notify::notice_error_code(static_cast<int16_t>(std::to_underlying(Error::INSUFFICIENT_RAM)));
}
/// @return The popup that says @p what was copied.
inline l10n::TextId copied(ClipboardWhat what) {
	switch (what) {
	case ClipboardWhat::Notes:
		return l10n::TextId::NotesCopied;
	case ClipboardWhat::Pattern:
		return l10n::TextId::PatternSaved;
	case ClipboardWhat::Automation:
		break;
	}
	return l10n::TextId::AutomationCopied;
}
} // namespace detail

/// @brief Say what a copy of @p what did.
inline void show_copy(bind::CopyResult result, ClipboardWhat what) {
	using l10n::TextId;
	switch (result) {
	case bind::CopyResult::Copied:
		detail::clipboard_popup(detail::copied(what));
		return;
	case bind::CopyResult::Skipped:
		return;
	case bind::CopyResult::NothingToCopy:
		detail::clipboard_popup(TextId::NoAutomationToCopy);
		return;
	case bind::CopyResult::OutOfMemory:
		detail::clipboard_out_of_memory();
		return;
	}
}

/// @brief Say what a paste of @p what did: notes with nothing copied say nothing.
inline void show_paste(bind::PasteResult result, ClipboardWhat what) {
	using l10n::TextId;
	switch (result) {
	case bind::PasteResult::Pasted:
		detail::clipboard_popup(what == ClipboardWhat::Automation ? TextId::AutomationPasted : TextId::NotesPasted);
		return;
	case bind::PasteResult::Skipped:
		return;
	case bind::PasteResult::NothingToPaste:
		if (what == ClipboardWhat::Automation) {
			detail::clipboard_popup(TextId::NoAutomationToPaste);
		}
		return;
	case bind::PasteResult::Refused:
		detail::clipboard_popup(TextId::CantPasteAutomation);
		return;
	case bind::PasteResult::OutOfMemory:
		detail::clipboard_out_of_memory();
		return;
	}
}

/// @brief A lane's automation cleared (@p deleted): "Automation deleted"; nothing for a lane none could make.
inline void show_lane_cleared(bool deleted) {
	if (deleted) {
		detail::clipboard_popup(l10n::TextId::AutomationDeleted);
	}
}

/// @brief Every lane of an owner cleared (@p cleared): "Automation cleared".
inline void show_lanes_cleared(bool cleared) {
	if (cleared) {
		detail::clipboard_popup(l10n::TextId::AutomationCleared);
	}
}

} // namespace deluge::ui::scenes::services
