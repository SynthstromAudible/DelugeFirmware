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
import std.compat;

/// @brief A clip's linear recording begun, by id: undo aborts it and turns the clip off (where playback is running in
///        the session and nothing else makes that unwise); redo turns it on again. A clip the song no longer holds is
///        left alone.
class ConsequenceClipBeginLinearRecord final : public Consequence {
public:
	explicit ConsequenceClipBeginLinearRecord(deluge::project::ClipId clip);

	Error revert(TimeType time, ModelStack* modelStack) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return The clip whose recording began.
	[[nodiscard]] deluge::project::ClipId clip() const noexcept { return clip_; }

private:
	deluge::project::ClipId clip_;
};
