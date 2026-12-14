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
#include "project/baselines.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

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
	/// @param restore      Cables a linked clear took out, which this edit (its undo) gives back: refused with
	///                     Error::TooManyPatchCables where one has no slot.
	/// @param keeps_cables A route set to 0 takes out no cable: the undo of the route's creation, which made none, so
	///                     each cable a clip held before it stays.
	SetBaseline(project::BaselineAddress at, int32_t value, std::optional<uint8_t> polarity = {},
	            int64_t offset_shift = 0, std::vector<project::ClearedCable> restore = {}, bool keeps_cables = false)
	    : at_(at), value_(value), polarity_(polarity), offset_shift_(offset_shift), restore_(std::move(restore)),
	      keeps_cables_(keeps_cables) {}

	/// A route's strength set nonzero needs every set of the owner to patch within a voice's routes, else it is refused
	/// with Error::TooManyPatchCables, changing nothing. A clear needs no slot: it takes out each set's cable of the
	/// route holding nothing of its own, which its undo gives back.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] Error refusal(Context& ctx) const override;
	/// A route's: only a route needs a slot.
	[[nodiscard]] bool may_refuse() const noexcept override;
	/// Sets the route's strength in @p into; a param or CC needs no slot, and changes nothing there.
	void end_baselines(const project::Baselines& from, project::Baselines& into) const override;
	/// A route's clear frees its slot in every set lacking it.
	[[nodiscard]] bool frees_slots() const noexcept override;
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + restore_.capacity() * sizeof(project::ClearedCable);
	}
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::BASELINE; }
	/// Keeps its own value, polarity and shift (the oldest), and takes the cables a newer clear in the step took out:
	/// a sweep through 0 gives them back on undo.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// The same baseline: a scope's owner id is 27 bits.
	[[nodiscard]] bool same_target(const ReversibleEdit& other) const noexcept override {
		return static_cast<const SetBaseline&>(other).at_ == at_;
	}
	void keep_baselines(const project::OwnerId& owner, const project::DocBaselines& before,
	                    const project::DocBaselines& after) override;

private:
	project::BaselineAddress at_;
	int32_t value_;
	std::optional<uint8_t> polarity_;
	int64_t offset_shift_;
	std::vector<project::ClearedCable> restore_;
	bool keeps_cables_;
};

} // namespace deluge::edits
