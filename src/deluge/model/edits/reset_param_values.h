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
#include "model/edits/reversible_edit.h"
#include "project/owner_key.h"
#include "project/param_automation.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

namespace deluge::edits {

/// @brief Puts a param set back as it was: the inverse of ResetParamValues, and of itself. A song set holds the clock
///        too, where the reset moved it.
class RestoreParamSet final : public ReversibleEdit {
public:
	/// @param set   The set's owner: the song's own params (`master_params`), a track's or drum's set in a clip, or an
	///              audio clip's.
	/// @param lanes The set's lanes to put back.
	/// @param clock The song's samples per timer tick to put back (32.32), where the reset moved it.
	RestoreParamSet(project::OwnerKey set, project::DocParamManager lanes, std::optional<uint64_t> clock)
	    : set_(set), lanes_(std::move(lanes)), clock_(clock) {}
	/// @return A RestoreParamSet of the lanes (and clock) replaced; Error::BUG where the song holds no such set.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes and its lanes'.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @copydoc ReversibleEdit::keep_values
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override;

private:
	project::OwnerKey set_;
	project::DocParamManager lanes_;
	std::optional<uint64_t> clock_;
};

/// @brief Returns a set's values to its owner's baselines (#5425's Reset Param Values, project::reset_offsets): every
///        param, cable and CC lane at offset 0 with its automation kept, a cable or CC the owner holds nothing for
///        gone. A song reset that moves the tempo moves the clock with it.
class ResetParamValues final : public ReversibleEdit {
public:
	/// @param set The set the menu edits: the song's own params, a synth's, MIDI or CV track's set in the current clip,
	/// the
	///            selected drum's, the kit's own in the current clip, or an audio clip's.
	explicit ResetParamValues(project::OwnerKey set) : set_(set) {}
	/// @return A RestoreParamSet of the set as it was; Error::BUG where the song holds no such set.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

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
