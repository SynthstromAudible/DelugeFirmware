#include "model/edits/repeat_note_edit.h"

#include "base/error.h"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::edits {

uint64_t RepeatNoteEdit::merge_scope() const noexcept {
	return row_scope(square_.row, square_tag());
}

std::expected<Inverse, Error> RepeatNoteEdit::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, square_.row);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	NoteRow* row = target->row;
	Inverse inverse = SetRowNotes::for_run(ctx, *target, false, square_tag());
	const Error error =
	    row->editNoteRepeatAcrossAllScreens(static_cast<int32_t>(square_.pos), static_cast<int32_t>(square_.length),
	                                        stack, target->clip->getWrapEditLevel(), new_count_);
	if (error != Error::NONE) {
		return std::unexpected(error); // no room: nothing changed
	}
	return inverse;
}

} // namespace deluge::edits
