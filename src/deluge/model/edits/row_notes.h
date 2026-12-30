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
#include "project/note_address.h"
#include "project/topology/ids.h"

import std.compat;

class InstrumentClip;

namespace deluge::bridge {
struct RowTarget;
}

namespace deluge::edits {

/// @brief [interaction] The row @p address names, made again at @p y under its id when it is gone and melodic and no
///        row holds that y (a structural write, published at once).
/// @return The row, or nullopt: the clip gone, a kit row gone, or the y held by another row.
[[nodiscard]] std::optional<bridge::RowTarget> row_or_remade(Context& ctx, project::NoteRowAddress address, int32_t y,
                                                             bool kit);

/// @return The merge scope of the clip @p clip: never a row's.
[[nodiscard]] constexpr uint64_t clip_scope(project::ClipId clip) noexcept {
	return std::to_underlying(clip) | (1ULL << 63);
}

/// @return The merge scope of the row @p address names, further scoped by @p run_tag when not 0.
[[nodiscard]] uint64_t row_scope(project::NoteRowAddress address, uint32_t run_tag = 0) noexcept;

} // namespace deluge::edits
