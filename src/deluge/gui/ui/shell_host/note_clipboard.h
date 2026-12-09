#pragma once

/// @file
/// @brief The clipboard's host (`bind::NoteClipboard`), and what the legacy callers reach of it: the clip view's
///        gestures, the pattern files' write (`document_jobs.cpp`) and read, and the clear a pattern visit without
///        scaling starts each pattern from (both `pattern_loader.cpp`), and the automation editor's own clipboard.
///
/// The host holds three clipboards: the notes (which a pattern file is written from and read into), the automation
/// the clip view's knobs copy, and the automation the automation view's editor copies; each copy replaces only its own.

#include "base/error.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/note_clipboard.h"

#include <cstdint>
#include <optional>

class Deserializer;
class Serializer;

namespace deluge::gui::shell_host {

/// @brief How a pattern file is pasted.
struct PatternPaste {
	bool overwrite = true;           ///< the window's notes cleared first
	bool no_scaling = false;         ///< in the file's own width: the clip's length and zoom fitted to it
	bool preview_only = false;       ///< a preview: the step stays open, and a popup names the two widths
	bool selected_drum_only = false; ///< a kit clip's selected drum's row alone
};

/// @brief The host's clipboard port.
[[nodiscard]] deluge::ui::scenes::bind::NoteClipboard& note_clipboard();
/// @brief Send the clip view's gestures below to @p clipboard instead of the host's, for specs, which record what
///        the gestures ask. Nothing outside a spec calls this.
/// @param clipboard The clipboard, or null to put the host's back.
void route_note_clipboard(deluge::ui::scenes::bind::NoteClipboard* clipboard);

/// @brief LEARN + X: the clip view's shown window copied (`NoteClipboard::copy_notes`, every row).
bool copy_shown_notes();
/// @brief SHIFT + LEARN + X, or with CROSS SCREEN on top: the clipboard pasted over the clip view's shown window
///        (`NoteClipboard::paste_notes`), its notes first cleared when @p overwrite.
bool paste_shown_notes(bool overwrite);
/// @brief LEARN + a gold knob's push: that knob's automation over the shown window copied
///        (`NoteClipboard::copy_automation`).
bool copy_knob_automation(uint8_t mod_encoder);
/// @brief SHIFT + LEARN + a gold knob's push: the knob clipboard pasted onto that knob's param over the shown window
///        (`NoteClipboard::paste_automation`).
bool paste_knob_automation(uint8_t mod_encoder);

/// @return The current clip's window as the instrument clip view shows it: its first and past-the-last columns' ticks.
[[nodiscard]] deluge::ui::scenes::bind::ClipWindow shown_clip_window();

/// @brief The window's notes copied into the clipboard and written to @p writer as a pattern file, as
///        `NoteClipboard::copy_notes` copies them; a popup says the pattern is saved.
void write_pattern(Serializer& writer, deluge::ui::scenes::bind::ClipWindow window, bool selected_drum_only);
/// @brief The pattern file @p reader holds read into the clipboard and pasted over the window as @p paste says, in
///        the newest `PATTERN_PASTE` step (which a preview leaves open for the next).
/// @return `Error::NONE`; the version's error for a pattern of another version; `Error::INSUFFICIENT_RAM`.
Error read_pattern(Deserializer& reader, deluge::ui::scenes::bind::ClipWindow window, PatternPaste paste);
/// @brief The current clip's notes and their expression cleared (a kit's selected drum's row alone with
///        @p selected_drum_only), its automation kept, in the newest `PATTERN_PASTE` step: what a pattern visit
///        without scaling starts each pattern from.
void clear_for_pattern(bool selected_drum_only);
/// @brief Every clipboard the host holds emptied (the notes, the knobs' automation and the automation editor's), as
///        at boot.
void forget_note_clipboard();

/// @brief The automation of @p lane, the param the automation view's editor shows, over [@p start, @p end) copied
///        into the editor's clipboard, in place of what it held; none for no lane. A popup says whether there was any.
void copy_lane_automation(std::optional<project::ParamAddress> lane, int32_t start, int32_t end);
/// @brief The editor's clipboard pasted onto @p lane over [@p start, @p end), scaled to it: one `AUTOMATION_PASTE`
///        undo step, a playing song's automation re-read. A popup says so, or that there is nothing to paste or no
///        param to paste onto.
/// @return Whether it was pasted, which the editor redraws for.
bool paste_lane_automation(std::optional<project::ParamAddress> lane, int32_t start, int32_t end);

} // namespace deluge::gui::shell_host
