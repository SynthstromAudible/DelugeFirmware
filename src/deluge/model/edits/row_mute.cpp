#include "model/edits/row_mute.h"

#include "base/error.h"
#include "model/action/step_label.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/commit.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
import std;

namespace deluge::edits {

Error SetRowMute::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, row_);
	if (!target) {
		return Error::BUG;
	}
	target->row->setMuted(muted_);
	return Error::NONE;
}

void toggle_row_mute(::InstrumentClip& clip, ::NoteRow& row, Song& song) {
	if (const std::optional<project::NoteRowAddress> address = bridge::address_of(clip, row)) {
		SetRowMute edit{*address, !row.muted()};
		Context ctx{song, song.project};
		(void)apply(ctx, edit, model::StepLabel{.type = ActionType::MISC});
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, song, clip, row)) {
		row.toggleMute(stack, playbackHandler.isEitherClockActive() && song.isClipActive(&clip));
	}
}

} // namespace deluge::edits
