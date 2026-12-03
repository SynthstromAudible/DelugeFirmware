#include "model/edits/shift_note_row.h"

#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"

namespace deluge::edits {

uint64_t ShiftNoteRow::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> ShiftNoteRow::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	target->clip->shiftOnlyOneNoteRowHorizontally(stack, shiftAmount_, shiftAutomation_, shiftSequenceAndMPE_);
	return make_inverse<ShiftNoteRow>(address_, -shiftAmount_, shiftAutomation_, shiftSequenceAndMPE_);
}

bool ShiftNoteRow::absorb(ReversibleEdit& newer) {
	shiftAmount_ += static_cast<ShiftNoteRow&>(newer).shiftAmount_;
	return true;
}

} // namespace deluge::edits
