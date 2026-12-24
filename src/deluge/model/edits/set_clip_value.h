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
/// @brief The edit of one lane's clip value (#5425's layered editing): the lane's nodes keep their offsets, so an
/// automated curve moves with it. Its undo holds the clip value alone, never the nodes, and a turn's run is one step.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/param_address.h"

import std.compat;

namespace deluge::project {
struct DocBaselines;
struct OwnerKey;
} // namespace deluge::project

namespace deluge::edits {

/// @brief Make @p value the clip value of the lane at an address, unclamped: what it plays where it has no automation,
/// and what its automation's offsets are from. A route the set lacks is made; one left with no strength, no automation
/// and no baseline is taken out (#5425's delete-at-zero), its polarity kept for the undo.
class SetClipValue final : public ReversibleEdit {
public:
	/// @param address  The lane.
	/// @param value    Its clip value, unclamped.
	/// @param polarity A route the edit makes takes it; none takes its source's default.
	SetClipValue(project::ParamAddress address, int64_t value, std::optional<uint8_t> polarity = {})
	    : address_(address), amount_(value), polarity_(polarity) {}

	/// Tags the undo form's constructor.
	struct Undo {};
	/// @brief The undo form: the lane's clip offset over its owner's baseline (so a preset save keeping the set's
	/// values shifts it, and one keeping another's leaves it); a route made at @p polarity where the set lacks it, or
	/// taken out where @p removes_route.
	SetClipValue(Undo /*tag*/, project::ParamAddress address, int64_t offset, std::optional<uint8_t> polarity,
	             bool removes_route)
	    : address_(address), amount_(offset), polarity_(polarity), is_offset_(true), removes_route_(removes_route) {}

	/// A route the set lacks needs its slot: refused with Error::TooManyPatchCables, changing nothing, without one.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @brief Never refuses; says in the step's record states what its revert leaves its lane holding (the lane as the
	///        step's newer records leave it, at this clip value), so an older lane pair of the step is judged by that;
	///        where they leave its nodes at a state the live lane does not hold, the pair is judged by that state.
	[[nodiscard]] Error refusal(Context& ctx) const override;
	/// The lane it edits.
	[[nodiscard]] const project::ParamAddress& address() const noexcept { return address_; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::CLIP_VALUE; }
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	[[nodiscard]] bool same_target(const ReversibleEdit& other) const noexcept override {
		return static_cast<const SetClipValue&>(other).address_ == address_;
	}
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override;

private:
	project::ParamAddress address_;
	int64_t amount_; ///< the clip value, or (is_offset_) the clip offset
	std::optional<uint8_t> polarity_;
	bool is_offset_ = false;
	bool removes_route_ = false;
};

} // namespace deluge::edits
