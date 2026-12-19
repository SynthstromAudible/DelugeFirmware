#pragma once

/// @file
/// @brief The note and row param turns every note surface takes: whether a detent shows the value or changes it, and
///        what it then shows. A turn's first detent shows the value; a detent while its readout is up, or one in a
///        surface that shows the value as it changes (the menu's editors, the automation view's velocity), changes
///        it.

#include "project/note_params.h"
#include "ui/scenes/bind/ports/note_edits.h"

import std.compat;

namespace deluge::ui::scenes::services {

class NoteEditSession;
class NoteReadout;

/// @brief Turn the notes @p notes reach as @p change says (velocity, probability, iterance or fill), through @p edits,
///        by the rule of the surface that owns note edits in @p session; show the value on the session's readout, or
///        have the menu read it again.
void turn_notes(bind::NoteEdits& edits, NoteEditSession& session, std::span<const project::NoteSpan> notes,
                project::NoteParamChange change);

/// @brief Turn @p row's param as @p change says, through @p edits, by the rule of the surface that owns note edits in
///        @p session; show the value on the session's readout, or the error a change ran into.
void turn_row(bind::NoteEdits& edits, NoteEditSession& session, project::RowAddress row,
              project::RowParamChange change);

/// @brief Show a velocity read on @p readout: one value as "Velocity: N" unless @p value_shown_elsewhere (the
///        automation view's velocity editor draws it), mixed notes as which way @p offset moved them.
void show_velocity(NoteReadout& readout, const bind::SeenVelocity& seen, int32_t offset, bool value_shown_elsewhere);

} // namespace deluge::ui::scenes::services
