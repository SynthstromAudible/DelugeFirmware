#include "model/edits/set_note_row_length.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/edit.h"
#include "model/edits/lane_changes.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "project/capture_stores.h"
#include "project/doc_note_row.h"
#include "project/note_address.h"
#include "project/version_capture.h"
import std.compat;

extern bool shouldResumePlaybackOnNoteRowLengthSet; // note_row.cpp: set false while a revert changes lengths

namespace deluge::edits {

uint64_t SetNoteRowLength::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> SetNoteRowLength::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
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
	const int32_t oldPos = played_ ? played_->first : stack->getLastProcessedPos();
	const bool hadIndependentPlayPosBefore = played_ ? played_->second : row->hasIndependentPlayPos();
	// A shortening's lanes trimmed first, held by the step's lane record: the length's own trim then finds nothing past
	// the end
	if (newLength_ < stack->getLoopLength()) {
		if (const std::optional<LaneOwnerSpan> owner = row_owner(ctx.song, *target->clip, *row)) {
			(void)trim_lanes(ctx, std::span{&*owner, 1}, static_cast<uint32_t>(newLength_));
		}
	}
	row->setLength(stack, newLength_, oldPos, hadIndependentPlayPosBefore); // might resume playback
	return Inverse{};
}

namespace {

/// @return The row @p address names as @p step's pairs hold it before the step, or null where they hold none.
const project::DocNoteRow* row_before(const Action& step, const project::NoteRowAddress& address) {
	for (const Consequence* c = step.firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const ReversibleEdit* inverse = static_cast<const ConsequenceEdit*>(c)->inverse();
		if (inverse == nullptr || inverse->merge_key() != MergeKey::RECORD_PAIRS) {
			continue;
		}
		for (const auto& pair : static_cast<const RecordPairs*>(inverse)->pairs().of<project::NoteRowRecords>()) {
			if (pair.key == address) {
				return pair.before ? &*pair.before : nullptr;
			}
		}
	}
	return nullptr;
}

} // namespace

bool resume_trimmed_run(Context& ctx, project::NoteRowAddress address, int32_t new_length) {
	Action* step = actionLogger.firstAction[BEFORE];
	if (step == nullptr || !step->openForAdditions || step->type != ActionType::NOTEROW_LENGTH_EDIT
	    || !holds_run(*step, RunKey{.key = MergeKey::ROW_NOTES, .scope = row_scope(address)})) {
		return false;
	}
	const project::DocNoteRow* before = row_before(*step, address);
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address);
	if (before == nullptr || !target) {
		return false;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return false;
	}
	const int32_t length = stack->getLoopLength();
	const int32_t run_from =
	    before->loop_length_if_independent != 0 ? before->loop_length_if_independent : target->clip->loopLength();
	if (new_length <= length || run_from <= length) {
		return false; // not lengthening into what the run trimmed
	}
	shouldResumePlaybackOnNoteRowLengthSet = false; // the revert's length changes resume nothing; the caller does
	const bool reverted = actionLogger.revert(BEFORE, false, false);
	shouldResumePlaybackOnNoteRowLengthSet = true;
	return reverted;
}

} // namespace deluge::edits
