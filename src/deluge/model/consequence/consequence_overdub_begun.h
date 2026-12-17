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

#include "definitions_cxx.hpp"
#include "model/consequence/consequence.h"
#include "project/topology/ids.h"
#include <cstddef>

/// @brief A pending overdub's recording begun, by id: what that does to the session's play state. Its existence is the
///        RemoveClip inverse recorded beside it (older in the step: undo removes the overdub after this has stopped
///        it; redo adds it back before this turns it on).
class ConsequenceOverdubBegun final : public Consequence {
public:
	explicit ConsequenceOverdubBegun(deluge::project::ClipId clip);

	/// @brief BEFORE stops the overdub's notes, turns the clip it took its output from back on, aborts the recording
	///        and disarms it; AFTER leaves it off and disarmed, turns it on if it was on, and makes it its output's
	///        active clip if the output has none. A clip the song no longer holds is left alone.
	Error revert(TimeType time, ModelStack* modelStack) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	deluge::project::ClipId clip_;
	bool should_be_active_{false}; ///< Whether the overdub was on when undone: redo turns it on again.
};
