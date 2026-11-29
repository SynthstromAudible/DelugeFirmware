/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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
#include "definitions_cxx.hpp"
#include "model/consequence/consequence.h"
#include "project/topology/ids.h"
#include <cstdint>
#include <optional>

class Output;
class ClipInstance;
class Clip;

class ConsequenceClipInstanceExistence final : public Consequence {
public:
	ConsequenceClipInstanceExistence(Output* newOutput, ClipInstance* clipInstance, ExistenceChangeType newType);

	Error revert(TimeType time, ModelStack* modelStack) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

	Output* output;
	Clip* clip;
	int32_t pos;
	int32_t length;
	/// The instance's id when it was recorded, put back when the instance is made again, so an instance Edit's inverse
	/// in the same history still finds it; nullopt for one placed since the last refresh.
	std::optional<deluge::project::InstanceId> id;

	ExistenceChangeType type;
};
