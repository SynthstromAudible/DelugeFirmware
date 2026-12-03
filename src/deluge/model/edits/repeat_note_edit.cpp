#include "model/edits/repeat_note_edit.h"

#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"

namespace deluge::edits {

uint64_t RepeatNoteEdit::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> RepeatNoteEdit::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	NoteRow* row = target->row;
	Inverse inverse = SetRowNotes::of(*target, false, offset_);
	if (ctx.step != nullptr) {
		ctx.step->offset = offset_;
	}
	NoteRecordsByEdit quiet;
	row->editNoteRepeatAcrossAllScreens(squareStart_, squareWidth_, stack, ctx.step, wrapEditLevel_, newNumNotes_);
	return inverse;
}

} // namespace deluge::edits
