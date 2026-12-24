#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/param_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Shifts one lane's automation by some ticks, wrapping at a length: the automation editor's shift of the lane
///        it shows.
class ShiftLane final : public ReversibleEdit {
public:
	/// @param address The lane.
	/// @param amount  The ticks to shift by (signed).
	/// @param length  The length it wraps at: its row's, or its clip's.
	ShiftLane(project::ParamAddress address, int32_t amount, int32_t length)
	    : address_(address), amount_(amount), length_(length) {}

	/// @return No inverse: the step's lane record holds the lane; Error::UNSPECIFIED where the lane is gone or nothing
	///         moved. A run of one lane's shifts joins one step by its run (RunKey of MergeKey::LANE_SHIFT and
	///         lane_scope()), which its step opening names.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its lanes are held by the step's lane record, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ParamAddress address_;
	int32_t amount_;
	int32_t length_;
};

} // namespace deluge::edits
