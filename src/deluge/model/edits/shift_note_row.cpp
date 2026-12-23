#include "model/edits/shift_note_row.h"

#include "base/error.h"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/edits/shift_clip.h"
#include "model/model_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "project/param_address.h"
#include "project/version_capture.h"
import std.compat;

namespace deluge::edits {

uint64_t ShiftNoteRow::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> ShiftNoteRow::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	if (shifts_lanes_) {
		if (const std::optional<LaneOwnerSpan> owner = row_owner(ctx.song, *target->clip, *target->row)) {
			(void)change_lanes(ctx, std::span{&*owner, 1},
			                   [&](const LaneOwnerSpan& lanes_owner, const project::ParamAddress& address,
			                       project::DocAutoParam& lane) {
				                   return shift_lane_changed(ctx, lanes_owner, address, lane, shiftAmount_,
								                             shiftAutomation_, shiftSequenceAndMPE_);
			                   });
		}
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	target->clip->shiftOnlyOneNoteRowHorizontally(stack, shiftAmount_, shiftSequenceAndMPE_);
	return make_inverse<ShiftNoteRow>(address_, -shiftAmount_, shiftAutomation_, shiftSequenceAndMPE_,
	                                  /*shifts_lanes=*/false);
}

bool ShiftNoteRow::absorb(ReversibleEdit& newer) {
	shiftAmount_ += static_cast<ShiftNoteRow&>(newer).shiftAmount_;
	return true;
}

} // namespace deluge::edits
