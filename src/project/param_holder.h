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
/// @brief What holds a song's param state, so the steps a load runs over it (project/baselines.h) are written once for
/// the live song and a decoded document.

#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/clip_params.h"
#include "project/param_automation.h"
#include "project/topology/ids.h"

#include <concepts>
#include <optional>

namespace deluge::project {

/// @brief What holds a song's param state: the song's own set, each clip's, each owner's backed sets, the owners'
/// baselines, and which track each clip belongs to. The live song and a decoded document both do.
template <class T>
concept param_holder = requires(T& holder, const T& view, ClipId clip) {
	{ holder.master_params } -> std::same_as<DocParamManager&>;
	{ holder.clip_params } -> std::same_as<ClipParams&>;
	{ holder.backed_params } -> std::same_as<BackedParams&>;
	{ holder.baselines } -> std::same_as<Baselines&>;
	{ view.track_of(clip) } -> std::same_as<std::optional<TrackId>>;
};

} // namespace deluge::project
