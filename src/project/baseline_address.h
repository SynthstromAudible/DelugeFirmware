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
/// @brief Where a baseline is: its owner, and the param, route or CC of the owner (project/baselines.h). A control
/// of a lane under Track Link edits the baseline its lane reads.

#include "plugin/types/param.h"
#include "project/baselines.h"
#include "project/owner_key.h"
#include "project/param_address.h"

#include <optional>

namespace deluge::project {

class Song;

/// @brief A baseline's address: an engine param or a cable route (by its depth id) of @p owner, or a CC.
struct BaselineAddress {
	OwnerId owner;
	ParamSpace space{ParamSpace::ENGINE};
	plugin::ParamId id{};
	[[nodiscard]] constexpr bool operator==(const BaselineAddress&) const = default;
};

/// @brief The baseline @p address's lane reads, through baseline_owner_of(); none for a lane over no owner's baseline
/// (a melodic row's) or of a space with none (expression, the arp).
/// @param song    The song.
/// @param address The lane.
/// @return Its baseline's address, or none.
[[nodiscard]] inline std::optional<BaselineAddress> baseline_address_of(const Song& song, const ParamAddress& address) {
	if (address.space == ParamSpace::EXPRESSION || address.space == ParamSpace::ARP) {
		return std::nullopt;
	}
	const std::optional<OwnerId> owner = baseline_owner_of(song, OwnerKey::of(address));
	if (!owner) {
		return std::nullopt;
	}
	return BaselineAddress{.owner = *owner, .space = address.space, .id = address.id};
}

} // namespace deluge::project
