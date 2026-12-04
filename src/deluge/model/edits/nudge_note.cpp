#include "model/edits/nudge_note.h"

#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "modulation/params/param_manager.h"

namespace deluge::edits {

uint64_t NudgeNote::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> NudgeNote::apply(Context& ctx) {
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
	NoteRecordsByEdit quiet; // the snapshot above restores the notes; automation still records into ctx.step
	NoteRow* row = target->row;
	InstrumentClip* clip = target->clip;

	// Distance to the next note must be read BEFORE the nudge (it feeds the note-row MPE move below).
	const int32_t distanceTilNext = row->getDistanceToNextNote(intendedPos_, stack);

	const Error error = row->nudgeNotesAcrossAllScreens(intendedPos_, stack, ctx.step, clip->getWrapEditLevel(),
	                                                    offset_); // the clip's wrap editing: a setting of the clip
	if (error != Error::NONE) {
		return std::unexpected(error);
	}

	// Nudge automation + MPE at the NoteRow level (extends the row's stack in place).
	{
		ModelStackWithThreeMainThings* modelStackForNoteRow = stack->addOtherTwoThingsAutomaticallyGivenNoteRow();
		row->paramManager.nudgeAutomationHorizontallyAtPos(intendedPos_, offset_, modelStackForNoteRow->getLoopLength(),
		                                                   ctx.step, modelStackForNoteRow, nudgeAutomation_, nudgeMPE_,
		                                                   distanceTilNext);
	}

	// Nudge automation + MPE at the Clip level, on a stack of its own.
	{
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, &ctx.song, clip);
		const int32_t lengthBeforeLoop = clip->getLoopLength();
		ModelStackWithThreeMainThings* modelStackForClip =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*clip->output), &clip->paramManager);
		clip->paramManager.nudgeAutomationHorizontallyAtPos(intendedPos_, offset_, lengthBeforeLoop, ctx.step,
		                                                    modelStackForClip, nudgeAutomation_, nudgeMPE_);
	}
	return inverse;
}

} // namespace deluge::edits
