#pragma once

/// @file
/// @brief The clipboard's host (`bind::NoteClipboard`), and what the legacy callers reach of it: the clip view's
///        gestures, the pattern files' write (`document_jobs.cpp`) and read, and the clear a pattern visit without
///        scaling starts each pattern from (both `pattern_loader.cpp`).
///
/// The host holds two clipboards: the notes (which a pattern file is written from and read into) and the automation
/// the clip view's knobs copy; each copy replaces only its own. The automation view's editor keeps its own, in its
/// lane edits' host (`automation_edits()`).

#include "base/error.h"
#include "ui/scenes/bind/ports/note_clipboard.h"

import std.compat;

class Deserializer;
class Serializer;

namespace deluge::gui::shell_host {

/// @brief How a pattern file is pasted.
struct PatternPaste {
	bool overwrite = true;           ///< the window's notes cleared first
	bool no_scaling = false;         ///< in the file's own width: the clip's length and zoom fitted to it
	bool preview_only = false;       ///< a preview: the step stays open
	bool selected_drum_only = false; ///< a kit clip's selected drum's row alone
};

/// @brief What a pattern file's read did.
struct PatternRead {
	Error error = Error::NONE; ///< the version's error for a pattern of another version; `Error::INSUFFICIENT_RAM`
	/// What the paste did; `Skipped` for a window of no width or a read that failed.
	deluge::ui::scenes::bind::PasteResult pasted = deluge::ui::scenes::bind::PasteResult::Skipped;
	int32_t copied_width = 0; ///< the pattern's width, in ticks
};

/// @brief The host's clipboard port.
[[nodiscard]] deluge::ui::scenes::bind::NoteClipboard& note_clipboard();
/// @brief Send the clip view's gestures below to @p clipboard instead of the host's, for specs, which record what
///        the gestures ask. Nothing outside a spec calls this.
/// @param clipboard The clipboard, or null to put the host's back.
void route_note_clipboard(deluge::ui::scenes::bind::NoteClipboard* clipboard);

/// @brief LEARN + a gold knob's push: that knob's automation over the shown window copied
///        (`NoteClipboard::copy_automation`), and a popup saying so.
bool copy_knob_automation(uint8_t mod_encoder);
/// @brief SHIFT + LEARN + a gold knob's push: the knob clipboard pasted onto that knob's param over the shown window
///        (`NoteClipboard::paste_automation`), and a popup saying so.
bool paste_knob_automation(uint8_t mod_encoder);

/// @return The current clip's window as the instrument clip view shows it: its first and past-the-last columns' ticks.
[[nodiscard]] deluge::ui::scenes::bind::ClipWindow shown_clip_window();

/// @brief The window's notes copied into the clipboard and written to @p writer as a pattern file, as
///        `NoteClipboard::copy_notes` copies them.
[[nodiscard]] deluge::ui::scenes::bind::CopyResult
write_pattern(Serializer& writer, deluge::ui::scenes::bind::ClipWindow window, bool selected_drum_only);
/// @brief The pattern file @p reader holds read into the clipboard and pasted over the window as @p paste says, in
///        the newest `PATTERN_PASTE` step (which a preview leaves open for the next).
[[nodiscard]] PatternRead read_pattern(Deserializer& reader, deluge::ui::scenes::bind::ClipWindow window,
                                       PatternPaste paste);
/// @brief The current clip's notes and their expression cleared (a kit's selected drum's row alone with
///        @p selected_drum_only), its automation kept, in the newest `PATTERN_PASTE` step: what a pattern visit
///        without scaling starts each pattern from.
void clear_for_pattern(bool selected_drum_only);
/// @brief Every clipboard the host holds emptied (the notes, the knobs' automation and the automation editor's), as at
///        boot.
void forget_note_clipboard();

} // namespace deluge::gui::shell_host
