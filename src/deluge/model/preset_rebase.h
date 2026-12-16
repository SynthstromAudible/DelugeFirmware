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
/// @brief A preset save's values become its owners' baselines (#5425's "What moves"): the writers record what they
/// write (save::WrittenValues, through the serializer), and a successful save rebases (model::rebase_to_preset).

#include "base/error.h"
#include "definitions_cxx.hpp" // Error
#include "plugin/types/param.h"
#include "project/baselines.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/preset_baselines.h"

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

class ParamManager;
class Serializer;
class Song;

namespace deluge::save {

/// @brief What a preset's writers wrote, recorded as they wrote it (a value the file holds, though automation moved
/// on), and the set each owner's values were written from. Only a preset's writes record: a song's write layers or
/// automation, and the arp and expression lanes are not an owner's.
struct WrittenValues {
	project::WrittenValues values;
	/// The set each owner's values were written from, in the order written.
	std::vector<std::pair<project::OwnerId, const ParamManager*>> sets;
	/// The owner being written, and the blocks of its params being written (the writer's place).
	std::optional<project::OwnerId> owner;
	std::vector<const project::DocParamSet*> blocks;
};

/// @brief While it lives, the values @p out writes are @p manager's owner's, its params from @p blocks. Records
/// nothing where @p out records no preset (a song's write, or none recording) or @p manager reads no baselines.
class WrittenScope {
public:
	WrittenScope(Serializer& out, const ParamManager& manager,
	             std::initializer_list<const project::DocParamSet*> blocks);
	~WrittenScope();
	WrittenScope(const WrittenScope&) = delete;
	WrittenScope& operator=(const WrittenScope&) = delete;
	WrittenScope(WrittenScope&&) = delete;
	WrittenScope& operator=(WrittenScope&&) = delete;

private:
	WrittenValues* values_{nullptr};
	std::optional<project::OwnerId> owner_;
	std::vector<const project::DocParamSet*> blocks_;
};

/// @brief Record that @p out wrote @p value for param @p id of @p block, where @p block is the owner's being written.
void record_param(const Serializer& out, const project::DocParamSet& block, plugin::ParamId id, int32_t value);
/// @brief Record that @p out wrote @p route for the route of depth id @p depth.
void record_route(const Serializer& out, plugin::ParamId depth, project::RouteBaseline route);
/// @brief Record that @p out wrote @p value for CC @p cc.
void record_cc(const Serializer& out, uint8_t cc, int32_t value);

} // namespace deluge::save

namespace deluge::model {

/// @brief Make the values @p written records its owners' baselines in @p song: the set each was written from keeps its
/// values (its earlier undo records with it), every other set keeps its offsets and moves; a route or CC a set lacks
/// plays at the new baseline. All or nothing: on a refusal nothing changes.
/// @return Error::NONE, or Error::TooManyPatchCables where some set would patch more cables than a voice can.
[[nodiscard]] Error rebase_to_preset(::Song& song, const save::WrittenValues& written);

} // namespace deluge::model
