#include "model/edits/shift_clip.h"

#include "base/error.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_changes.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "project/param_address.h"
#include "project/param_edit.h"
#include "project/version_capture.h"

import std.compat;

namespace deluge::edits {

bool shift_lane_changed(Context& ctx, const LaneOwnerSpan& owner, const project::ParamAddress& address,
                        project::DocAutoParam& lane, int32_t amount, bool shift_automation,
                        bool shift_sequence_and_mpe) {
	const bool moves = address.space == project::ParamSpace::EXPRESSION ? shift_sequence_and_mpe : shift_automation;
	if (!moves) {
		return false;
	}
	note_lane(ctx, address, lane);
	return project::shift_changed(lane, amount, owner.length);
}

std::expected<Inverse, Error> ShiftClip::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
	::Clip* clip = ctx.song.clipForId(clip_.clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	bool lanes_moved = false;
	if (shifts_lanes_) {
		const std::vector<LaneOwnerSpan> owners = clip_wide_owners(ctx.song, *clip);
		lanes_moved = change_lanes(
		    ctx, owners,
		    [&](const LaneOwnerSpan& owner, const project::ParamAddress& address, project::DocAutoParam& lane) {
			    return shift_lane_changed(ctx, owner, address, lane, shiftAmount_, shiftAutomation_,
				                          shiftSequenceAndMPE_);
		    });
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &ctx.song, clip);
	const bool notes_moved = clip->shiftHorizontally(stack, shiftAmount_, shiftSequenceAndMPE_) && shiftSequenceAndMPE_;
	shifted_ = notes_moved || lanes_moved;
	if (shifts_lanes_ && !shifted_) {
		return std::unexpected(Error::UNSPECIFIED); // nothing moved: no step
	}
	if (shiftAutomation_) {
		clip->forgetTimedMainKeys(); // main's lanes did not move with the clip's
	}
	return make_inverse<ShiftClip>(clip_, -shiftAmount_, shiftAutomation_, notes_moved, /*shifts_lanes=*/false);
}

bool ShiftClip::absorb(ReversibleEdit& newer) {
	auto& later = static_cast<ShiftClip&>(newer);
	if (later.shiftSequenceAndMPE_ != shiftSequenceAndMPE_) {
		return false; // one moved its notes and one could not: no one amount takes both back
	}
	shiftAmount_ += later.shiftAmount_;
	return true;
}

} // namespace deluge::edits
