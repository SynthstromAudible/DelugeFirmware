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

#include "modulation/params/param.h"
#include "plugin/types/param.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/param_automation.h"

import std.compat;

namespace deluge::project {
class Song;
} // namespace deluge::project

namespace deluge::bridge {

/// @brief A runtime param: its collection kind and its index there (a cable's packed word for PATCH_CABLE).
struct RuntimeParam {
	deluge::modulation::params::Kind kind;
	int32_t index;
	[[nodiscard]] constexpr bool operator==(const RuntimeParam&) const = default;
};

/// @brief The runtime param that @p target names for an owner of @p owner's plugin.
///
/// @param owner  The owner's plugin.
/// @param target The param.
/// @return The runtime collection kind and index, or nullopt when the owner's plugin has no such param.
[[nodiscard]] std::optional<RuntimeParam> runtimeParamOf(project::OwnerPlugin owner,
                                                         deluge::project::ParamTarget target);

/// @brief The target of the runtime's param at @p index of a @p kind collection, owned by an owner of @p owner's
/// plugin; the inverse of runtimeParamOf. An unpatched set its owner's init has not named yet (kind NONE) is numbered
/// as the owner's unpatched params.
///
/// @param owner The owner's plugin.
/// @param kind  The runtime collection kind.
/// @param index The param's runtime index (the packed cable word for a patch cable).
/// @return The target, or nullopt when the owner's plugin has no such param.
[[nodiscard]] std::optional<deluge::project::ParamTarget>
targetOf(project::OwnerPlugin owner, deluge::modulation::params::Kind kind, int32_t index);

// UI-facing code names params through targetOf / runtimeParamOf; the functions below are the bridge's numbering,
// used by the edit path and addressOf.

/// @brief The id the runtime's param at @p index of a @p kind collection has.
///
/// Engine params go through their engine's map (the Deluge instrument's for a sound's patched and unpatched params,
/// the host chain's table's for a global effectable's, the instrument's depth ids for a patch cable,
/// whose index is the runtime's packed cable word); a host space's param (MPE expression, a MIDI CC) keeps its index as
/// its id. An unpatched set not yet named by its owner's init (kind NONE) is numbered as unpatched. An index past the
/// runtime's byte range names no param.
///
/// @param kind  The runtime collection kind.
/// @param index The param's runtime index within the collection (the packed cable word for a patch cable).
/// @return The param's id.
[[nodiscard]] deluge::plugin::ParamId paramIdOf(deluge::modulation::params::Kind kind, int32_t index);

/// @brief Where a @p kind collection keeps the param @p id: its runtime index, through the same engine map as
/// paramIdOf; for a host space's param, the id itself.
///
/// @param kind The runtime collection kind.
/// @param id   The param's id.
/// @return The runtime index, or nullopt when the collection's engine has no such param.
[[nodiscard]] std::optional<int32_t> runtimeIndexOf(deluge::modulation::params::Kind kind, deluge::plugin::ParamId id);

/// @brief The id of a @p kind collection's first param: the id its store's first lane has.
///
/// @param kind The runtime collection kind.
/// @return The first param's id.
[[nodiscard]] deluge::plugin::ParamId firstParamId(deluge::modulation::params::Kind kind);

/// @brief Where @p store keeps the lane of the param at runtime index @p index of a @p kind collection. A store holds
/// its lanes in id order (DocParamSet), which the runtime's order need not be, so the index goes through the param's
/// id.
///
/// @param store The collection's store.
/// @param kind  The runtime collection kind.
/// @param index The param's runtime index within the collection.
/// @return The lane's position in the store, or nullopt when the store does not hold the param.
[[nodiscard]] std::optional<size_t> laneIndexOf(const deluge::project::DocParamSet& store,
                                                deluge::modulation::params::Kind kind, int32_t index);

/// @brief The depth id of the runtime's packed cable word @p word: a cable's destination descriptor with its source
/// added (the param in bits 0-7, the sources from the param outward in bits 8-15, 16-23 and 24-31, 0xFF when absent).
///
/// @param word The runtime's packed cable word.
/// @return The cable's depth id.
[[nodiscard]] deluge::plugin::ParamId cableDepthIdOf(uint32_t word);

/// @brief The runtime's packed cable word of the depth id @p depth; the inverse of cableDepthIdOf.
///
/// @param depth A cable's depth id.
/// @return The packed cable word.
[[nodiscard]] uint32_t cableWordOf(deluge::plugin::ParamId depth);

/// @brief cableDepthIdOf for a cable a set's list names by its word: the project::CableDepthOf the model's baseline
///        functions are handed.
[[nodiscard]] deluge::plugin::ParamId depthOfCableWord(deluge::plugin::ParamId cable);

/// @brief cableWordOf as the id a set's list names the cable by: the inverse of depthOfCableWord.
[[nodiscard]] deluge::plugin::ParamId cableWordIdOf(deluge::plugin::ParamId depth);

/// @brief Whether @p owner in @p song has param @p id: the project::ParamNamed the model's baseline steps are handed. A
/// synth track's or a sound drum's set has a slot for every unpatched param a kit has, past the instrument's own.
[[nodiscard]] bool ownerNamesParam(const deluge::project::Song& song, const deluge::project::OwnerId& owner,
                                   deluge::plugin::ParamId id);

/// @brief The address space a @p kind collection's ids are in: an engine's table for a sound's or a global
/// effectable's params and a patch cable's depth, else the host's own (expression, MIDI CC).
///
/// @param kind The runtime collection kind.
/// @return The param space.
[[nodiscard]] deluge::project::ParamSpace spaceOf(deluge::modulation::params::Kind kind);

/// @brief The model store a runtime @p kind collection binds to, or nullptr when it has none (a MIDI CC collection,
/// patch cables). The runtime's patched set binds an engine's first block, its unpatched set the second.
///
/// @param doc  The model's param manager.
/// @param kind The runtime collection kind.
/// @return The store slot, or nullptr when the kind has none.
[[nodiscard]] std::optional<deluge::project::DocParamSet>* storeFor(deluge::project::DocParamManager& doc,
                                                                    deluge::modulation::params::Kind kind);
/// @copydoc storeFor(deluge::project::DocParamManager&, deluge::modulation::params::Kind)
[[nodiscard]] const std::optional<deluge::project::DocParamSet>* storeFor(const deluge::project::DocParamManager& doc,
                                                                          deluge::modulation::params::Kind kind);

/// @brief The address of the runtime's param at @p index of a @p kind collection owned by @p owner.
///
/// @param owner   The owner of the collection.
/// @param kind    The runtime collection kind.
/// @param index   The param's runtime index within the collection.
/// @param clip_id The owning clip's id, when the param is clip-scoped.
/// @return The param's address.
[[nodiscard]] deluge::project::ParamAddress addressOf(deluge::project::OwnerId owner,
                                                      deluge::modulation::params::Kind kind, int32_t index,
                                                      std::optional<uint32_t> clip_id = std::nullopt);

} // namespace deluge::bridge
