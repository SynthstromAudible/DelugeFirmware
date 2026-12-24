#pragma once

#include "gui/ui/undo_record.h"
import std.compat;

class Action;
class InstrumentClip;

namespace deluge::gui::ui {

/// @brief Installs the UI's record of undo steps into the action logger: from then on each step's view is kept as it
///        opens and changes, and undo and redo take the user back to it. Called once by the composition root.
void installUndoNavigation();

/// @return The UI's record of the undo steps.
[[nodiscard]] UndoRecord& undo_record();

/// @return What the UI keeps of @p step, or null when it keeps nothing (no record was installed when it opened).
[[nodiscard]] UndoView* undo_view(const Action& step);

/// @brief Takes @p clip's view scroll now as its scroll after @p step.
void note_clip_y_scroll_after(const Action& step, const InstrumentClip& clip);

/// @brief Sends the logger the UI's decisions on the steps at the heads of its lists: which may take additions (the
///        newest, made under the root on screen) and which may revert now (a step made under another root reverts
///        only with no UI mode on). `send_engine_decisions` calls it with the others, and the record when the heads
///        change.
void send_step_gates();

} // namespace deluge::gui::ui
