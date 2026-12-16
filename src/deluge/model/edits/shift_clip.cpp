#include "model/edits/shift_clip.h"

#include "base/error.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "project/baselines.h"
#include "project/lane_records.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_edit.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

namespace deluge::edits {

std::optional<project::LaneRecord> shift_lane_recorded(const LaneOwnerSpan& owner, const project::ParamAddress& address,
                                                       project::DocAutoParam& lane, int32_t amount,
                                                       bool shift_automation, bool shift_sequence_and_mpe) {
	const bool moves = address.space == project::ParamSpace::EXPRESSION ? shift_sequence_and_mpe : shift_automation;
	if (!moves) {
		return std::nullopt;
	}
	return project::shift_recorded(lane, amount, owner.length);
}

std::expected<Inverse, Error> ShiftClip::apply(Context& ctx) {
	::Clip* clip = ctx.song.clipForId(clip_.clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	RecordedLanes back;
	if (lanes_) {
		if (!lanes_->run(ctx)) {
			return std::unexpected(Error::BUG); // refusal() turns away a way back whose lanes are not as it left them
		}
		back = std::move(*lanes_);
	}
	else {
		const std::vector<LaneOwnerSpan> owners = clip_wide_owners(ctx.song, *clip);
		back = RecordedLanes{record_lanes(ctx, owners,
		                                  [&](const LaneOwnerSpan& owner, const project::ParamAddress& address,
		                                      project::DocAutoParam& lane) {
			                                  return shift_lane_recorded(owner, address, lane, shiftAmount_,
			                                                             shiftAutomation_, shiftSequenceAndMPE_);
		                                  }),
		                     LaneDirection::Undo};
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &ctx.song, clip);
	const bool notes_moved = clip->shiftHorizontally(stack, shiftAmount_, shiftSequenceAndMPE_) && shiftSequenceAndMPE_;
	shifted_ = notes_moved || !back.empty();
	if (!lanes_ && !shifted_) {
		return std::unexpected(Error::UNSPECIFIED); // nothing moved: no step
	}
	if (shiftAutomation_) {
		clip->forgetTimedMainKeys(); // main's lanes did not move with the clip's
	}
	return make_inverse<ShiftClip>(clip_, -shiftAmount_, shiftAutomation_, notes_moved, std::move(back));
}

Error ShiftClip::refusal(Context& ctx) const {
	return lanes_ ? lanes_->refusal(ctx) : Error::NONE;
}

void ShiftClip::keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
                            const project::DocBaselines& after) {
	if (lanes_) {
		lanes_->keep_values(set, before, after);
	}
}

std::size_t ShiftClip::memory_bytes() const noexcept {
	return sizeof(*this) + (lanes_ ? lanes_->held_bytes() : 0);
}

bool ShiftClip::absorb(ReversibleEdit& newer) {
	auto& later = static_cast<ShiftClip&>(newer);
	if (later.shiftSequenceAndMPE_ != shiftSequenceAndMPE_) {
		return false; // one moved its notes and one could not: no one amount takes both back
	}
	shiftAmount_ += later.shiftAmount_;
	if (later.lanes_) {
		if (lanes_) {
			lanes_->absorb_newer(std::move(*later.lanes_));
		}
		else {
			lanes_ = std::move(later.lanes_);
		}
	}
	return true;
}

} // namespace deluge::edits
