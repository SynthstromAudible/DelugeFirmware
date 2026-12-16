#include "model/edits/paste_note_row.h"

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

uint64_t PasteNoteRow::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> PasteNoteRow::apply(Context& ctx) {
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
	if (!row->paste(stack, notes_, scaleFactor_, screenStartPos_, screenEndPos_)) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	return inverse;
}

} // namespace deluge::edits
