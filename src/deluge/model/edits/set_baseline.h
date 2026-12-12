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
/// @brief The edit of one baseline (Track Link): a control of a linked track's lane makes its value the baseline,
/// every clip of the track following with its offset kept. A turn's run is one undo step; a preset save between the
/// edit and its undo moves what the undo restores by the save's move, so undo moves every value by what the edit did.

#include "definitions_cxx.hpp"
#include "model/edits/reversible_edit.h"
#include "project/baseline_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::project {
struct DocBaselines;
struct OwnerId;
} // namespace deluge::project

namespace deluge::edits {

/// @brief Make @p value the baseline at @p at: an engine param's, a route's (with its polarity) or a CC's. Every clip
/// of the owner keeps its offset, so each value moves with it.
class SetBaseline final : public ReversibleEdit {
public:
	/// @param at           The baseline.
	/// @param value        Its new value: a param's, a route's amount (0 erases the route) or a CC's (0 erases it).
	/// @param polarity     A route's new polarity; none keeps the route's.
	/// @param offset_shift Added to every clip offset of the owner's lanes of @p at: what an undo keeps that @p value
	///                     cannot hold, after a preset save moved the baseline (#5425's offset shift).
	SetBaseline(project::BaselineAddress at, int32_t value, std::optional<uint8_t> polarity = {},
	            int64_t offset_shift = 0)
	    : at_(at), value_(value), polarity_(polarity), offset_shift_(offset_shift) {}

	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::BASELINE; }
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	void keep_baselines(const project::OwnerId& owner, const project::DocBaselines& before,
	                    const project::DocBaselines& after) override;

private:
	project::BaselineAddress at_;
	int32_t value_;
	std::optional<uint8_t> polarity_;
	int64_t offset_shift_;
};

} // namespace deluge::edits
