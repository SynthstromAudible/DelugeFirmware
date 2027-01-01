#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

import std.compat;

class InstrumentClip;
class NoteRow;
class Song;

namespace deluge::edits {

/// @brief Mutes or unmutes a row: a muted row's playing note stops, an unmuted one resumes where playback is.
class SetRowMute final : public Edit {
public:
	/// @param row   The row.
	/// @param muted Whether it is to be muted.
	SetRowMute(project::NoteRowAddress row, bool muted) : row_(row), muted_(muted) {}

	/// @brief Writes the row's mute alone: its record goes into the step, and the row's note follows its mute from the
	///        song's change feed (RecordFollowers), as it does on an undo or a redo.
	/// @return Error::BUG for a row that is gone.
	Error apply(Context& ctx) override;

private:
	project::NoteRowAddress row_;
	bool muted_;
};

/// @brief [interaction] A gesture's mute toggle of @p row in @p clip: SetRowMute committed as a MISC step of its own
///        when the row is addressable (folded into the newest step when none may open), the row's toggle alone (no
///        undo) otherwise.
/// Called with no edit's recording open: the row's note follows its mute from the record's pair, which a recording
/// open around it would hold until its own commit, or (an edit that records nothing) drop.
void toggle_row_mute(::InstrumentClip& clip, ::NoteRow& row, Song& song);

} // namespace deluge::edits
