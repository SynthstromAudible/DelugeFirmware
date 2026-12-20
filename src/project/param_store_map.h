/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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
#pragma once

/// @file
/// @brief The map a song's param managers live in: each manager a record (record_store.h) that an undo step may share,
/// its edits guarded as param-store edits, which leave the render running (it reads the stores only as published).

#include "project/edit_guard.h"
#include "project/param_automation.h"
#include "project/record_store.h"

import std.compat;

namespace deluge::project {

/// @brief Param managers by key, each a record a copy of the map shares until either side writes it.
template <class Key>
using ParamStoreMap = RecordStore<Key, DocParamManager, ModelEdit::ParamStore, ModelEdit::ParamStore>;

/// @return Whether @p a and @p b hold managers under the same keys, each equal by value, whichever versions hold them.
template <class Key>
[[nodiscard]] bool same_managers(const ParamStoreMap<Key>& a, const ParamStoreMap<Key>& b) {
	return a.size() == b.size() && std::ranges::all_of(a, [&](const auto& entry) {
		       const DocParamManager* const other = b.find(entry.first);
		       return other != nullptr && *other == entry.second;
	       });
}

} // namespace deluge::project
