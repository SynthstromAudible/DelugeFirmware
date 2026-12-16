#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"
#include "project/lane_records.h"
#include "project/param_address.h"
#include "project/param_automation.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

namespace deluge::edits {

/// @brief Shifts a clip's contents (notes and MPE, automation, as asked) by some ticks, wrapping at its length: an
///        instrument clip's rows or an audio clip's sample.
class ShiftClip final : public ReversibleEdit {
public:
	/// @param clip                The clip.
	/// @param shiftAmount         The ticks to shift by (signed).
	/// @param shiftAutomation     Whether its automation shifts too.
	/// @param shiftSequenceAndMPE Whether its notes and MPE shift.
	ShiftClip(project::ClipAddress clip, int32_t shiftAmount, bool shiftAutomation, bool shiftSequenceAndMPE)
	    : clip_(clip), shiftAmount_(shiftAmount), shiftAutomation_(shiftAutomation),
	      shiftSequenceAndMPE_(shiftSequenceAndMPE) {}
	/// @brief The way back of a shift: its notes shifted by @p shiftAmount, its lanes taken as @p lanes recorded them.
	ShiftClip(project::ClipAddress clip, int32_t shiftAmount, bool shiftAutomation, bool shiftSequenceAndMPE,
	          RecordedLanes lanes)
	    : clip_(clip), shiftAmount_(shiftAmount), shiftAutomation_(shiftAutomation),
	      shiftSequenceAndMPE_(shiftSequenceAndMPE), lanes_(std::move(lanes)) {}

	/// @return The way back: ShiftClip of the same clip by the opposite amount, holding the record of each lane it
	///         changed; Error::BUG for a clip that is gone, Error::UNSPECIFIED when nothing moved (shifted() false).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return The way back's refusal: a lane changed since its record (RecordedLanes::refusal()).
	[[nodiscard]] Error refusal(Context& ctx) const override;
	[[nodiscard]] bool may_refuse() const noexcept override { return lanes_.has_value() && !lanes_->empty(); }
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override;
	/// @return Its own bytes and its lanes' records.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return CLIP_SHIFT: a run of one clip's shifts is one inverse.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::CLIP_SHIFT; }
	/// @return The clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override { return clip_.clip_id; }
	/// @brief Adds the newer shift's amount and takes in its lanes' records: one inverse undoes the run. A run back
	/// where
	///        it began keeps its step.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;
	/// @return Whether anything moved.
	/// @pre Valid only after apply().
	[[nodiscard]] bool shifted() const { return shifted_; }

private:
	project::ClipAddress clip_;
	int32_t shiftAmount_;
	bool shiftAutomation_;
	bool shiftSequenceAndMPE_;
	bool shifted_ = false;
	std::optional<RecordedLanes> lanes_; ///< On the way back: the lanes as recorded, not shifted again.
};

/// @brief The record of shifting @p lane of @p owner by @p amount, where a shift moves it: an MPE lane with the notes
///        (@p shift_sequence_and_mpe), any other as @p shift_automation asks; none where it does not move or nothing
///        changed.
[[nodiscard]] std::optional<project::LaneRecord>
shift_lane_recorded(const LaneOwnerSpan& owner, const project::ParamAddress& address, project::DocAutoParam& lane,
                    int32_t amount, bool shift_automation, bool shift_sequence_and_mpe);

} // namespace deluge::edits
