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

#include "base/error.h"
#include "model/edits/edit.h"
#include "project/owner_key.h"
#include "project/param_automation.h"

import std.compat;

namespace deluge::edits {

/// @brief Returns a set's values to its owner's baselines (#5425's Reset Param Values, project::reset_offsets): every
///        param, cable and CC lane at offset 0 with its automation kept, a cable or CC the owner holds nothing for
///        gone. A song reset that moves the tempo moves the clock with it.
class ResetParamValues final : public Edit {
public:
	/// @param set The set the menu edits: the song's own params, a synth's, MIDI or CV track's set in the current clip,
	///            the selected drum's, the kit's own in the current clip, or an audio clip's.
	explicit ResetParamValues(project::OwnerKey set) : set_(set) {}
	/// @brief Notes each of the set's lanes, then resets it: the step's lane pairs and its manager's pair give it
	///        back.
	/// @return Error::NONE; Error::BUG where the song holds no such set.
	[[nodiscard]] Error apply(Context& ctx) override;
	/// @return Whether a reset of @p set in @p ctx would change anything.
	[[nodiscard]] static bool changes(Context& ctx, const project::OwnerKey& set);

private:
	project::OwnerKey set_;
};

/// @brief The menu's reset of @p set: nothing, with no step opened and the redo history kept, where it would change
///        nothing; else ResetParamValues as one undo step of its own, refused with nothing changed where no step can
///        open (the arrangement records).
/// @return Error::NONE, or the refusal.
[[nodiscard]] Error reset_param_values(Context& ctx, const project::OwnerKey& set);

/// @brief Have the player follow @p set's lanes, which went from @p before to what the model now holds: each lane
///        republished, each cable that came or went patched again at once, the CCs followed.
void follow_param_set(::Song& song, const project::OwnerKey& set, const project::DocParamManager& before);

} // namespace deluge::edits
