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
/// @brief Where a runtime read finds a param of the instrument's or the host chain's table: its index in the runtime's
/// patched or unpatched set, and the store a global effectable's unpatched params bind to.

#include "model/project_bridge/param_ids.h"
#include "modulation/params/param.h"
#include "plugin/types/param.h"
#include "project/param_automation.h"
import std.compat;
import deluge.base.contract;
import deluge.instruments.classic.params;

namespace deluge::bridge {

/// @brief The runtime's index of the instrument's patched param @p id.
/// @param id One of the instrument's patched ids.
/// @return The index into a sound's PatchedParamSet.
[[nodiscard]] constexpr int32_t patchedIndex(plugin::ParamId id) {
	deluge::contract::audit(instruments::classic::params::kParamBlocks[0].contains(id));
	return static_cast<int32_t>(instruments::classic::params::flat_index(id));
}

/// @brief The runtime's index of an owner's unpatched param.
/// @param id The owner's id: one of its unpatched ids.
/// @return The index into the owner's UnpatchedParamSet.
[[nodiscard]] constexpr int32_t unpatchedIndex(plugin::ParamId id) {
	deluge::contract::audit(id.value >= modulation::params::UNPATCHED_START
	                        && id.value
	                               < modulation::params::UNPATCHED_START + modulation::params::kMaxNumUnpatchedParams);
	return static_cast<int32_t>(id.value - modulation::params::UNPATCHED_START);
}

/// @brief The store of a global effectable's unpatched params (the song's master chain, a kit's, an audio clip's).
/// @param doc The owner's param manager.
/// @return The store slot.
[[nodiscard]] inline std::optional<project::DocParamSet>& globalEffectableStoreOf(project::DocParamManager& doc) {
	return *storeFor(doc, modulation::params::Kind::UnpatchedGlobal);
}
/// @copydoc globalEffectableStoreOf(project::DocParamManager&)
[[nodiscard]] inline const std::optional<project::DocParamSet>&
globalEffectableStoreOf(const project::DocParamManager& doc) {
	return *storeFor(doc, modulation::params::Kind::UnpatchedGlobal);
}

} // namespace deluge::bridge
