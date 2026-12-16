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
/// edit and its undo moves what the undo restores by the save's move (the step's versions of the baselines and its
/// BaselineLanes' shift), so undo moves every value by what the edit did.

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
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
///
/// Its step holds the owner's baselines' versions either side (versioned()): undo restores the baseline field by
/// field, refused where it changed since. Its inverse, a BaselineLanes, undoes what no record holds: the cables a clear
/// took out. A CC the edit gave a clip lacking it stays after the undo (#5425's).
class SetBaseline final : public ReversibleEdit {
public:
	/// @param at       The baseline.
	/// @param value    Its new value: a param's, a route's amount (0 erases the route) or a CC's (0 erases it).
	/// @param polarity A route's new polarity; none keeps the route's.
	SetBaseline(project::BaselineAddress at, int32_t value, std::optional<uint8_t> polarity = {})
	    : at_(at), value_(value), polarity_(polarity) {}
	/// A route's strength set nonzero needs every set of the owner to patch within a voice's routes, else it is refused
	/// with Error::TooManyPatchCables, changing nothing. A clear needs no slot: it takes out each set's cable of the
	/// route holding nothing of its own, which its undo gives back.
	/// @return A BaselineLanes.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] Error refusal(Context& ctx) const override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::BaselineAddress at_;
	int32_t value_;
	std::optional<uint8_t> polarity_;
};

/// @brief What a SetBaseline's step undoes beside its baselines' versions: every clip offset of the owner's lanes of
/// the baseline moved by a shift (what a baseline restored after a preset save cannot hold, #5425's offset shift), and
/// the cables of a route's clear given back or taken again. It never writes the baselines: the step's record pairs do.
class BaselineLanes final : public ReversibleEdit {
public:
	/// @param at           The baseline.
	/// @param value        The baseline its step's versions give back when this applies (kept for the shift).
	/// @param other        The baseline they give back when its inverse applies.
	/// @param offset_shift Added to every clip offset of the owner's lanes of @p at.
	/// @param restore      Cables a clear took out, given back: refused with Error::TooManyPatchCables where one has
	///                     no slot.
	/// @param clears       Takes out each set's cable of the route holding nothing of its own (a clear's redo).
	BaselineLanes(project::BaselineAddress at, int32_t value, int32_t other, int64_t offset_shift,
	              std::vector<project::ClearedCable> restore, bool clears)
	    : at_(at), value_(value), other_(other), offset_shift_(offset_shift), restore_(std::move(restore)),
	      clears_(clears) {}
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// A route's: the cables it gives back, and the route as the step leaves it (Context::step_end), need their slots.
	[[nodiscard]] Error refusal(Context& ctx) const override;
	/// A route's: only a route needs a slot.
	[[nodiscard]] bool may_refuse() const noexcept override;
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + restore_.capacity() * sizeof(project::ClearedCable);
	}
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::BASELINE; }
	/// Keeps its own values and clear, adds the newer shift, and takes the cables a newer clear in the step took out:
	/// a sweep through 0 gives them back on undo.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// The same baseline: a scope's owner id is 27 bits.
	[[nodiscard]] bool same_target(const ReversibleEdit& other) const noexcept override {
		return static_cast<const BaselineLanes&>(other).at_ == at_;
	}
	/// The baselines its step gives back move as the save moved them; what an int32 cannot hold goes to the shift.
	void keep_baselines(const project::OwnerId& owner, const project::DocBaselines& before,
	                    const project::DocBaselines& after) override;

private:
	project::BaselineAddress at_;
	int32_t value_;
	int32_t other_;
	int64_t offset_shift_;
	std::vector<project::ClearedCable> restore_;
	bool clears_;
};

} // namespace deluge::edits
