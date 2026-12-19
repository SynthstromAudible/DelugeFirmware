#pragma once

/// @file
/// @brief Note and row turns through the host's NoteEdits and the shell's note-edit session, as a scene takes them:
///        the turn rule of `services/note_turns.h` and the host's writes together.

#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/note_edits.h"
#include "project/note_params.h"
#include "ui/scenes/services/note_turns.h"

import std.compat;

namespace deluge::ui::scenes::spec {

/// @brief Turn the notes @p notes reach as @p change says, as the surface that owns note edits turns them.
inline void turn_notes(std::span<const project::NoteSpan> notes, project::NoteParamChange change) {
	services::turn_notes(gui::shell_host::note_edits(), gui::ui::shared_note_edit_session(), notes, change);
}

/// @brief Turn @p row as @p change says, as the surface that owns note edits turns it.
inline void turn_row(project::RowAddress row, project::RowParamChange change) {
	services::turn_row(gui::shell_host::note_edits(), gui::ui::shared_note_edit_session(), row, change);
}

} // namespace deluge::ui::scenes::spec
