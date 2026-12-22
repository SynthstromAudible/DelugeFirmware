#pragma once

/// @file
/// @brief The shell host's entry points that `shell_host/drum_creator.cpp` defines.

#include "base/error.h"
#include "model/edits/version_visit.h"
#include "project/note_address.h"
import std.compat;

namespace deluge::ui::scenes::bind {
class DrumCreator;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @return The drum creator, for the current kit clip.
[[nodiscard]] deluge::ui::scenes::bind::DrumCreator& drum_creator();

/// @brief The drum creator opened on a new sample drum for @p row of the current kit clip, the drum selected: the
///        sample browser, or for @p record the recorder. A creator that refuses to open leaves the drum as an ordinary
///        empty drum (`shell_host/drum_creator.cpp`).
/// @return `Error::NONE` for the creator opened; `Error::NO_ERROR_BUT_GET_OUT` for a row on no current kit clip; the
///         error that made no drum, or `Error::UNSPECIFIED` for a guest that refused to open. The caller says it.
/// The browser's creator makes its drum in the sample visit (`gui/ui/sample_visit.h`), opening it unless the caller
/// has: Back with no sample undoes it.
/// @param row_is_new Whether the caller made @p row in the visit (`empty_kit_row`).
Error enter_drum_creator(project::NoteRowAddress row, bool record, bool row_is_new = false);

/// @brief The current kit clip's row at pad row @p y if it plays no drum, else a new row at that end of its rows
///        (below the rows for @p y under them), the selection kept on its row (`shell_host/drum_creator.cpp`).
/// @param step Where a new row lands: an undo step, or a visit's held step; none files no undo step.
/// @return The row; none when no row could be had.
[[nodiscard]] std::optional<project::NoteRowAddress>
empty_kit_row(int32_t y, const std::optional<deluge::edits::Landing>& step = std::nullopt);

} // namespace deluge::gui::shell_host
