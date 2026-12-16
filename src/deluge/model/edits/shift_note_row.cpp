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
#include "project/baselines.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>

namespace deluge::edits {

uint64_t ShiftNoteRow::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> ShiftNoteRow::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	RecordedLanes back;
	if (lanes_) {
		if (!lanes_->run(ctx)) {
			return std::unexpected(Error::BUG); // refusal() turns away a way back whose lanes are not as it left them
		}
		back = std::move(*lanes_);
	}
	else if (const std::optional<LaneOwnerSpan> owner = row_owner(ctx.song, *target->clip, *target->row)) {
		back = RecordedLanes{record_lanes(ctx, std::span{&*owner, 1},
		                                  [&](const LaneOwnerSpan& lanes_owner, const project::ParamAddress& address,
		                                      project::DocAutoParam& lane) {
			                                  return shift_lane_recorded(lanes_owner, address, lane, shiftAmount_,
			                                                             shiftAutomation_, shiftSequenceAndMPE_);
		                                  }),
		                     LaneDirection::Undo};
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	target->clip->shiftOnlyOneNoteRowHorizontally(stack, shiftAmount_, shiftSequenceAndMPE_);
	return make_inverse<ShiftNoteRow>(address_, -shiftAmount_, shiftAutomation_, shiftSequenceAndMPE_, std::move(back));
}

Error ShiftNoteRow::refusal(Context& ctx) const {
	return lanes_ ? lanes_->refusal(ctx) : Error::NONE;
}

void ShiftNoteRow::keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
                               const project::DocBaselines& after) {
	if (lanes_) {
		lanes_->keep_values(set, before, after);
	}
}

std::size_t ShiftNoteRow::memory_bytes() const noexcept {
	return sizeof(*this) + (lanes_ ? lanes_->held_bytes() : 0);
}

bool ShiftNoteRow::absorb(ReversibleEdit& newer) {
	auto& later = static_cast<ShiftNoteRow&>(newer);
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
