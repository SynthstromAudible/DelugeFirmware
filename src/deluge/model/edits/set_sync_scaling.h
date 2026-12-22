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
/// @brief The song's sync-scaling clip as an undo step: the clip whose length scales the input clock.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"

import std.compat;

namespace deluge::edits {

/// @brief Makes the clip numbered @p clip the song's sync-scaling clip (none for no clip), re-deriving the tick
///        magnitudes from its length and re-syncing the internal ticks to the input ticks.
///
/// Its inverse is a SetSyncScaling of the clip it replaced, holding the tick magnitudes as they were: undo gives them
/// back exactly, which re-deriving from the old clip's length does not. A clip that is no longer in the song refuses
/// it, with nothing changed. The transport is no versioned record, so the step holds this inverse.
class SetSyncScaling final : public ReversibleEdit {
public:
	/// The tick magnitudes a sync-scaling clip gave the song.
	struct Magnitudes {
		int32_t inside_world;
		int32_t offset_from_bpm;
	};

	/// @param clip  The clip's durable id; none for no sync-scaling clip.
	/// @param exact The tick magnitudes to set; none to derive them from the clip's length.
	explicit SetSyncScaling(std::optional<uint32_t> clip, std::optional<Magnitudes> exact = std::nullopt)
	    : clip_{clip}, exact_{exact} {}

	/// @return A SetSyncScaling of the clip and magnitudes replaced; Error::UNSPECIFIED when the clip is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Error::UNSPECIFIED when its clip is no longer in the song: the undo is refused before anything changes.
	[[nodiscard]] Error refusal(Context& ctx) const override;
	/// @return Whether it names a clip, which may have gone.
	[[nodiscard]] bool may_refuse() const noexcept override { return clip_.has_value(); }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::optional<uint32_t> clip_;
	std::optional<Magnitudes> exact_;
};

} // namespace deluge::edits
