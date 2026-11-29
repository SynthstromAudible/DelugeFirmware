/*
 * Copyright © 2019-2023 Synthstrom Audible Limited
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

#include "model/consequence/consequence.h"
#include <cstdint>

class Clip;
class AudioClip;

class ConsequenceClipLength final : public Consequence {
public:
	ConsequenceClipLength(Clip* newClip, int32_t oldLength);
	Error revert(TimeType time, ModelStack* modelStack) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

	Clip* clip;
	int32_t lengthToRevertTo;

	/// @brief Which AudioClip sample marker a length change moved.
	enum class Marker : uint8_t { NONE, START, END };
	Marker marker{Marker::NONE}; ///< The marker this length change also moved (reverted through the AudioClip's
	                             ///< setter); NONE for non-audio clips.
	AudioClip* audioClip{nullptr};
	uint64_t markerValueToRevertTo{};
};
