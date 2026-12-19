#pragma once

/// @file
/// @brief The clip screen's clipboard: a window of a clip's notes, or of a knob's automation, copied and pasted over
///        another window. The clipboard itself is the host's; a scene names only the windows.

#include "project/clip_address.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief The clip window a copy reads or a paste fills, in ticks: [@p start, @p end) of @p clip, the screen as the
///        clip view shows it.
struct ClipWindow {
	project::ClipAddress clip{};
	int32_t start = 0;
	int32_t end = 0;
	bool operator==(const ClipWindow&) const = default;
};

/// @brief What a copy did.
enum class CopyResult : uint8_t {
	Copied,
	Skipped,       ///< a window of no width, or no clip or knob param to copy from: nothing to say
	NothingToCopy, ///< (automation) a param with none over the window
	OutOfMemory,
};

/// @brief What a paste did.
enum class PasteResult : uint8_t {
	Pasted,
	Skipped,        ///< a window of no width, or no clip to paste into: nothing to say
	NothingToPaste, ///< nothing copied
	Refused,        ///< (automation) no param to paste onto, or a window past the lane's end
	OutOfMemory,    ///< the paste stopped where it got to
};

/// @brief Copy and paste of a clip's notes and automation; the clipboard is the host's. Each says what it did, and
///        the caller says so (`services/clipboard_notices.h`).
class NoteClipboard {
public:
	virtual ~NoteClipboard() = default;
	/// @brief The window's notes copied, in place of what the clipboard held: every row, the rows with a held
	///        audition alone while one is held, or a kit's selected drum alone with @p selected_drum_only; each note
	///        cut at the window's end.
	virtual CopyResult copy_notes(ClipWindow window, bool selected_drum_only) = 0;
	/// @brief The copied notes pasted over the window from its start, scaled from the copied window's width to its
	///        own: a kit's on the rows the copy's rows were on, a melodic clip's on the same scale steps (the same
	///        pitches when one clip has a scale and the other does not), the window's notes first cleared when
	///        @p overwrite. One `NOTES_PASTE` undo step; nothing copied or a window of no width changes nothing.
	virtual PasteResult paste_notes(ClipWindow window, bool overwrite) = 0;
	/// @brief The automation of the param on @p mod_encoder (the gold knob of the selected pair) over the window
	///        copied, in place of what the knob clipboard held.
	virtual CopyResult copy_automation(ClipWindow window, uint8_t mod_encoder) = 0;
	/// @brief The knob clipboard's automation pasted onto @p mod_encoder's param over the window, scaled to it (its
	///        cable made where it is one not made yet): one `AUTOMATION_PASTE` undo step.
	virtual PasteResult paste_automation(ClipWindow window, uint8_t mod_encoder) = 0;
	/// @return Whether the clipboard holds copied rows, which a paste of notes needs.
	[[nodiscard]] virtual bool holds_notes() const = 0;
	/// @return Whether the knob clipboard holds automation.
	[[nodiscard]] virtual bool holds_automation() const = 0;
};

} // namespace deluge::ui::scenes::bind
