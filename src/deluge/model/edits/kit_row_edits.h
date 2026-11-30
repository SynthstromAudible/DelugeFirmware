/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "model/edits/edit.h"
#include "project/doc_drum.h"
#include "project/topology/ids.h"

#include <cstdint>
#include <expected>
#include <optional>

class InstrumentClip;
class Kit;

/// Writes to a kit's rows and to the links of its clips' rows that record no undo. Each writes the records only, in a
/// RecordOperation: at its outermost end the kit-row reconciler makes the drums follow (model/instrument/
/// kit_reconciler.h) and the track table is republished.
namespace deluge::edits::writes {

/// @brief Adds a row to @p kit at @p at (clamped to its rows), its record @p drum, under @p id or a newly minted one.
/// @return The row's id, or the error: BUG for a kit the records hold no rows for, or an id another drum's record
///         holds.
[[nodiscard]] std::expected<project::KitRowId, Error>
add_kit_row(Context& ctx, ::Kit& kit, int32_t at, project::DocDrum drum, std::optional<project::KitRowId> id = {});

/// @brief Removes the row @p id from @p kit (nothing when it has none). Its record stays, and its drum hibernates, so a
///        row re-added under the id takes them back.
void remove_kit_row(Context& ctx, ::Kit& kit, project::KitRowId id);

/// @brief Moves the row @p id of @p kit to @p to (clamped to its rows).
void move_kit_row(Context& ctx, ::Kit& kit, project::KitRowId id, int32_t to);

/// @brief Makes the row @p row of @p clip play the kit row @p kit_row, or no drum.
/// @return BUG when @p clip has no row @p row.
[[nodiscard]] Error set_note_row_kit_row(Context& ctx, ::InstrumentClip& clip, project::NoteRowId row,
                                         std::optional<project::KitRowId> kit_row);

} // namespace deluge::edits::writes
