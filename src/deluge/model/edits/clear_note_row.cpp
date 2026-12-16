#include "model/edits/clear_note_row.h"

#include "base/error.h"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "project/param_address.h"
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>

namespace deluge::edits {

uint64_t ClearNoteRow::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> ClearNoteRow::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	Inverse inverse = SetRowNotes::for_run(ctx, *target);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	NoteRow* row = target->row;
	std::optional<RecordedLanes> lanes;
	if (const std::optional<LaneOwnerSpan> owner = row_owner(ctx.song, *target->clip, *row)) {
		lanes = clear_lanes(ctx, std::span{&*owner, 1}, [&](const project::ParamAddress& address) {
			return address.space == project::ParamSpace::EXPRESSION ? clearSequenceAndMPE_ : clearAutomation_;
		});
	}
	row->clear(stack, clearAutomation_, clearSequenceAndMPE_);
	if (inverse && lanes) {
		static_cast<SetRowNotes&>(*inverse).hold_lanes(std::move(*lanes));
	}
	return inverse;
}

} // namespace deluge::edits
