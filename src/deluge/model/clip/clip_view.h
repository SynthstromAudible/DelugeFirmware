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

#include "plugin/types/voice_priority.h"
#include "project/launch_style.h"

import std.compat;

class Clip;

namespace deluge::model {

/// @brief What the render reads of a clip's records: its fields' loop length, section and launch style, and an audio
///        clip's attack and voice priority. Plain values, copied whole: the render keeps one per clip
///        (Clip::played_view()), given before it can reach the clip and replaced by the take of a batch naming it.
struct ClipView {
	int32_t loop_length{0};
	uint8_t section{0};
	project::LaunchStyle launch_style{project::LaunchStyle::DEFAULT};
	/// An audio clip's record's; an instrument clip's stays the record default.
	int32_t attack{std::numeric_limits<int32_t>::min()};
	/// An audio clip's record's; an instrument clip's stays the record default.
	plugin::VoicePriority voice_priority{plugin::VoicePriority::Medium};

	bool operator==(const ClipView&) const = default;
};

/// @brief [interaction] @p clip's view as its records stand.
/// @return The view.
[[nodiscard]] ClipView view_of(const Clip& clip);

/// @brief [interaction] [render] Gives the render @p clip's view as its records stand, where the render cannot reach
/// the clip
///        or is held off: at the clip's bind to its records (its making) and at its listing, under the list's hold. A
///        take replaces it from then on.
///        On the render (a clip it made, or a spare it takes as it notes it made), it reads the clip's records as its
///        own, probed, and leaves the interaction tier's newest view to the clip's listing.
void give_view(Clip& clip);

/// @return [interaction] The render's writes of any clip's view since boot (Clip::render_view_writes()): where they
///         moved since the last batch, the batch carries again the views of the clips the render wrote.
[[nodiscard]] uint32_t render_view_writes_total() noexcept;

} // namespace deluge::model
