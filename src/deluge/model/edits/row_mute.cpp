#include "model/edits/row_mute.h"

#include "base/error.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include <expected>
#include <optional>

namespace deluge::edits {

std::expected<Inverse, Error> SetRowMute::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, row_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	const bool was = target->row->muted();
	if (was != muted_) {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
		if (stack == nullptr) {
			return std::unexpected(Error::BUG);
		}
		target->row->toggleMute(stack, playbackHandler.isEitherClockActive() && ctx.song.isClipActive(target->clip));
	}
	return make_inverse<SetRowMute>(row_, was);
}

void toggle_row_mute(::InstrumentClip& clip, ::NoteRow& row, Song& song) {
	if (const std::optional<project::NoteRowAddress> address = bridge::address_of(clip, row)) {
		SetRowMute edit{*address, !row.muted()};
		Context ctx{song, song.project};
		(void)apply(ctx, edit, StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED});
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, song, clip, row)) {
		row.toggleMute(stack, playbackHandler.isEitherClockActive() && song.isClipActive(&clip));
	}
}

} // namespace deluge::edits
