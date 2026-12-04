#include "model/edits/move_notes.h"

#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_set.h"

#include <array>

namespace deluge::edits {

namespace {

/// @brief A note on its way: its values, and its MPE stolen from the source row.
struct Moving {
	int32_t to_y;
	Note note;
	std::array<StolenParamNodes, kNumExpressionDimensions> stolen{};
};

/// @brief Steals (@p steal) or puts back (!@p steal) the MPE of the note at @p pos on @p stack's row.
void move_mpe(ModelStackWithNoteRow& stack, int32_t pos, Action* step, Moving& moving, bool steal) {
	NoteRow& row = *stack.getNoteRow();
	ParamCollectionSummary* summary = row.paramManager.getExpressionParamSetSummary();
	auto* mpe = static_cast<ExpressionParamSet*>(summary->paramCollection);
	if (mpe == nullptr) {
		return;
	}
	const int32_t distance = row.getDistanceToNextNote(pos, &stack);
	const int32_t loop_length = stack.getLoopLength();
	ModelStackWithParamCollection* collection =
	    stack.addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(mpe, summary);
	for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
		AutoParam* param = &mpe->params[m];
		ModelStackWithAutoParam* with_param = collection->addAutoParam(m, param);
		if (steal) {
			param->stealNodes(with_param, pos, distance, loop_length, step, &moving.stolen[m]);
		}
		else {
			param->insertStolenNodes(with_param, pos, distance, loop_length, step, &moving.stolen[m]);
		}
	}
}

} // namespace

std::expected<Inverse, Error> MoveNotes::apply(Context& ctx) {
	const project::ClipId clip_id{clip_.clip_id};
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	// The rows before: every source, and every destination that is there already
	std::vector<project::NoteRowId> ids;
	for (const NoteMove& move : moves_) {
		ids.push_back(move.from.row);
		if (NoteRow* to = clip->getNoteRowForYNote(move.to_y)) {
			if (const std::optional<project::NoteRowId> id = to->row_id()) {
				ids.push_back(*id);
			}
		}
	}
	// No room for the snapshot leaves the inverse empty: the move goes ahead and the history is marked broken
	Inverse inverse = SetRowsNotes::of(*clip, ids);
	auto* rows = inverse ? static_cast<SetRowsNotes*>(inverse.get()) : nullptr;

	NoteRecordsByEdit quiet; // the snapshot restores the notes; their MPE records into ctx.step
	std::vector<Moving> moving;
	try {
		moving.reserve(moves_.size());
	} catch (deluge::exception&) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	// First, each note's values and MPE, taken from its source row
	for (const NoteMove& move : moves_) {
		const std::optional<bridge::RowTarget> from = bridge::row_target(ctx.song, move.from);
		if (!from) {
			continue;
		}
		Note* note = from->row->notes.tryGet(from->row->notes.firstAtOrAfter(move.pos));
		if (note == nullptr || note->pos != move.pos) {
			continue;
		}
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *from->clip, *from->row);
		if (stack == nullptr) {
			continue;
		}
		Moving& taken = moving.emplace_back(Moving{.to_y = move.to_y, .note = *note});
		move_mpe(*stack, move.pos, ctx.step, taken, true);
	}
	// Then every note off its source row: not while the rows are walked
	for (const NoteMove& move : moves_) {
		const std::optional<bridge::RowTarget> from = bridge::row_target(ctx.song, move.from);
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = from ? bridge::row_stack_of(memory, ctx.song, *from->clip, *from->row) : nullptr;
		if (stack != nullptr) {
			from->row->deleteNoteByPos(stack, move.pos, ctx.step);
		}
	}
	// Then onto the destination rows, made where the clip has none
	for (Moving& taken : moving) {
		NoteRow* to = clip->getNoteRowForYNote(taken.to_y);
		if (to == nullptr) {
			{
				model::RecordOperation operation{ctx.song};
				to = clip->make_row_at(taken.to_y);
			}
			if (to == nullptr) {
				continue;
			}
			if (const std::optional<project::NoteRowId> id = to->row_id(); id && rows != nullptr) {
				rows->add({.id = *id, .y = taken.to_y, .kit = false, .notes = {}}); // undo empties the row it made
			}
		}
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *clip, *to);
		if (stack == nullptr) {
			continue;
		}
		const Note& note = taken.note;
		if (to->attemptNoteAdd(note.pos, note.length, note.velocity, note.probability, note.iterance, note.fill, stack,
		                       ctx.step)
		    == 0) {
			continue;
		}
		if (std::ranges::any_of(taken.stolen, [](const StolenParamNodes& s) { return s.num != 0; })) {
			to->paramManager.ensureExpressionParamSetExists(false);
		}
		move_mpe(*stack, note.pos, ctx.step, taken, false);
	}
	// The put-back copies the stolen nodes: theirs to free, a note that found no place included
	for (Moving& taken : moving) {
		for (StolenParamNodes& stolen : taken.stolen) {
			if (stolen.num != 0) {
				delugeDealloc(stolen.nodes);
			}
		}
	}
	clip->expectEvent();
	return inverse;
}

} // namespace deluge::edits
