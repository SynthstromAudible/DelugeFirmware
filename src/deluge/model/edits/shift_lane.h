#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/reversible_edit.h"
#include "project/param_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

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
	/// @brief The way back of a shift: the lane taken as @p lanes recorded it.
	ShiftLane(project::ParamAddress address, RecordedLanes lanes) : address_(address), lanes_(std::move(lanes)) {}

	/// @return The way back, holding the lane's record; Error::UNSPECIFIED where the lane is gone or nothing moved.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return The way back's refusal: the lane changed since its record (RecordedLanes::refusal()).
	[[nodiscard]] Error refusal(Context& ctx) const override;
	[[nodiscard]] bool may_refuse() const noexcept override { return lanes_.has_value() && !lanes_->empty(); }
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override;
	/// @return Its own bytes and its lane's records.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return LANE_SHIFT: a run of one lane's shifts is one inverse.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::LANE_SHIFT; }
	/// @return The lane (lane_scope()).
	[[nodiscard]] uint64_t merge_scope() const noexcept override { return lane_scope(address_); }
	[[nodiscard]] bool same_target(const ReversibleEdit& other) const noexcept override {
		return static_cast<const ShiftLane&>(other).address_ == address_;
	}
	/// @brief Takes in the newer shift's record: one inverse undoes the run, the newest shift first.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;

private:
	project::ParamAddress address_;
	int32_t amount_{0};
	int32_t length_{0};
	std::optional<RecordedLanes> lanes_; ///< On the way back: the lane as recorded, not shifted again.
};

} // namespace deluge::edits
