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
/// @file
/// @brief How a song reaches a lane by its address, the tree's lanes and those an app holds outside it (a melodic note
/// row's MPE lanes), and the sink a transaction hands a write to see a lane's value before it is written.

#include "project/param_address.h"
#include "project/shared.h"

namespace deluge::project {

class DocAutoParam;
class Song;

/// @brief Reaches a lane by its address. The song's default reaches the tree's lanes alone (Song::read_param,
///        Song::resolveParam); an app that holds lanes outside the tree installs one that reaches those too.
struct LaneAccess {
	/// @return The lane, to read, or nullptr where the address names none.
	const DocAutoParam* (*read)(const Song& song, const ParamAddress& address, void* context){nullptr};
	/// @return The lane, to write, or nullptr where the address names none.
	DocAutoParam* (*write)(Song& song, const ParamAddress& address, void* context){nullptr};
	/// Told of each lane a transaction notes, as it stands before the write (what plays it may be the app's, not
	/// the lane's: a note's expression); none where the app keeps nothing of it.
	void (*noting)(const Song& song, const ParamAddress& address, const DocAutoParam& lane, void* context){nullptr};
	/// @return The lane, to write, made first where its owner lacks it and drops lanes (a CC); nullptr where the
	///         address names no lane the app can make. Null: write's.
	DocAutoParam* (*make)(Song& song, const ParamAddress& address, void* context){nullptr};
	/// @return Whether the lane was held: dropped where its owner drops lanes (a CC), else left unautomated at
	///         offset 0. Null: the lane write reaches is cleared.
	bool (*drop)(Song& song, const ParamAddress& address, void* context){nullptr};
	/// What the app's functions are given.
	void* context{nullptr};
};

/// @brief What runs before a lane is written or restored, with its value as it stands.
struct LaneNoted {
	void (*note)(const ParamAddress& key, const Shared<DocAutoParam>& before, void* context){nullptr};
	void* context{nullptr};
	/// @return Whether note() keeps @p key's value as it stands: a transaction that keeps what it notes, under a
	/// recorded
	///         write, with @p key not noted yet. Null keeps every lane.
	bool (*wants)(const ParamAddress& key, void* context){nullptr};
};

} // namespace deluge::project
