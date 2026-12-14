#pragma once

/// @file
/// @brief The clip screen's commands beyond `ClipEdits` that the instrument clip and automation views both run: the
///        key transposed, a kit row saved, the MIDI learns on a row's pads, quantize ended and the clip doubled.

#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"

#include <cstdint>

namespace deluge::ui::scenes::bind {

/// @brief The clip screen's commands beyond `ClipEdits`: what the instrument clip and automation views both run.
///        Scale mode, the key, the instrument buttons and the colour shift are `ClipEdits`' (`enter_scale_mode`,
///        `exit_scale_mode`, `change_root_note`, `change_device`, `shift_colour`).
///
/// A clip that is not the current one is left alone. Each command that edits the song is one undo step.
/// @brief What the open note or note-row editor's menu does after a gesture under it.
enum class NoteMenuRefresh : uint8_t {
	ReadAgain, ///< the focused item reads its value again: the selection it edits changed
};

class ClipCommands {
public:
	virtual ~ClipCommands() = default;
	/// @brief The song's key moved by @p offset semitones, @p clip's scroll kept on the same notes.
	/// @return Whether the key moved; false when it would leave the range, which makes no undo step.
	virtual bool transpose_key(project::ClipAddress clip, int32_t offset) = 0;
	/// @brief A kit row's drum saved as a preset (SAVE with its audition pad).
	/// @return Whether the save browser opened; false for a row with no sound drum.
	virtual bool save_kit_row(project::NoteRowAddress row) = 0;
	/// @brief MIDI learn on a row's mute pad or audition pad, pressed or released.
	/// @param row The row the pad shows; a kit row's mute and input are its drum's, a melodic row's audition pad
	///        learns its instrument's input.
	/// @param on Whether the pad is pressed.
	virtual void learn_mute_pad(project::RowAddress row, bool on) = 0;
	virtual void learn_audition_pad(project::RowAddress row, bool on) = 0;
	/// @brief The tempo encoder's quantize started over held auditions: they go silent, and the audition pads pressed
	///        while it runs add rows to it, silent too.
	virtual void start_quantize(project::ClipAddress clip) = 0;
	/// @brief The tempo encoder's quantize ended (its audition pad let go). The audition's own release is the caller's.
	///        Quantize stays while another audition is held.
	virtual void stop_quantize(project::ClipAddress clip) = 0;
	/// @brief @p clip's length doubled, its notes repeated (SHIFT + the length's shortcut).
	/// @return Whether it doubled; false at the longest a clip may be, which shows the limit instead.
	virtual bool double_length(project::ClipAddress clip) = 0;
	/// @brief SELECT with notes held: the note editor on the left-most held note, or legacy's refusal popup.
	/// @return Whether the editor opened.
	virtual bool open_note_editor(project::ClipAddress clip) = 0;
	/// @brief SELECT with one row auditioned: the note-row editor on it, or legacy's refusal popup.
	/// @return Whether the editor opened.
	virtual bool open_note_row_editor(project::ClipAddress clip) = 0;
	/// @brief The open note or note-row editor's menu follows a gesture under it (@p what); nothing with neither open.
	virtual void refresh_note_menu(NoteMenuRefresh what) = 0;
};

} // namespace deluge::ui::scenes::bind
