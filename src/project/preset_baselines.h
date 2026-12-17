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
/// A preset save makes the values it wrote its owners' baselines (#5425's "What moves"): the set it saved keeps its
/// values, every other set of the owner keeps its offsets and so moves with the new baselines. This is the pure half:
/// what the writers wrote, the tables it makes, and the sets prepared before anything changes.

#include "plugin/types/param.h"
#include "project/baselines.h"
#include "project/containers.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"

#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vector>

namespace deluge::project {

class Song;

/// @brief What a preset's writers wrote of each owner: each value as the file holds it, the last write of an id
/// winning. A route a preset loads as nothing (a depth route of a route with no strength) is written at 0.
struct WrittenValues {
	struct Owner {
		model_map<plugin::ParamId, int32_t> params;       ///< by param id
		model_map<plugin::ParamId, RouteBaseline> routes; ///< by depth id, with the polarity written
		model_map<uint8_t, int32_t> ccs;                  ///< a MIDI preset's, a CC its clip lacks at its baseline
	};
	model_map<OwnerId, Owner> owners;

	void param(const OwnerId& owner, plugin::ParamId id, int32_t value) { owners[owner].params[id] = value; }
	void route(const OwnerId& owner, plugin::ParamId depth, RouteBaseline route) {
		owners[owner].routes[depth] = route;
	}
	void cc(const OwnerId& owner, uint8_t cc, int32_t value) { owners[owner].ccs[cc] = value; }
};

/// @brief Keep each value of @p set as @p before resolves it, over @p after: each offset takes the difference. A set a
/// preset save keeps, and what an undo record holds of it, both move so.
void keep_values(DocParamManager& set, const DocBaselines& before, const DocBaselines& after);

/// @brief The table a preset save makes of @p now from @p written: each written param's value; the routes written
/// nonzero, with their polarity (a route of @p now not written, or written 0, goes); the CCs written nonzero.
[[nodiscard]] DocBaselines preset_baselines(const DocBaselines& now, const WrittenValues::Owner& written);

/// @brief Why a preset save's values cannot become the baselines.
enum class RebaseRefusal : uint8_t {
	TooManyRoutes, ///< some set would patch more than kMaxRoutesPerSet cables
};

/// @brief One owner's move, prepared: its tables before and after, and each of its sets as it will be.
struct OwnerMove {
	OwnerId owner;
	DocBaselines before;
	DocBaselines after;
	std::vector<std::pair<OwnerKey, DocParamManager>> sets; ///< each by its key: a backed set's, or a clip's own
};

/// @brief Every owner's move of a preset save, prepared and checked; applying it cannot fail.
struct PresetRebase {
	std::vector<OwnerMove> moves;
};

/// @brief Prepare the move @p written makes of @p song's baselines. Each set of @p kept keeps its values (its offsets
/// take the difference of its baselines); every other set keeps its offsets. A cable or CC left at offset 0 with no
/// automation whose route or CC the save clears plays nothing and goes; a set lacking a CC the save makes nonzero gains
/// it at offset 0 (it sends it). Every set must then patch its own cables and the routes it lacks within
/// kMaxRoutesPerSet, or no more than it held before (a set loaded past them, which the move does not push further).
/// @param kept     The sets the preset was written from.
/// @param depth_of How a set's cable list names a cable's depth.
[[nodiscard]] std::expected<PresetRebase, RebaseRefusal> prepare_preset_rebase(const Song& song,
                                                                               const WrittenValues& written,
                                                                               std::span<const OwnerKey> kept,
                                                                               CableDepthOf depth_of = nullptr);

/// @brief Make @p rebase's tables the owners' and its sets theirs.
void apply_preset_rebase(Song& song, PresetRebase rebase);

} // namespace deluge::project
