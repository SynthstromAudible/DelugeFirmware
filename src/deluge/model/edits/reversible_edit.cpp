#include "model/edits/reversible_edit.h"

#include "memory/memory_allocator_interface.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence_edit.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"

namespace deluge::edits {

void InverseDelete::operator()(ReversibleEdit* edit) const noexcept {
	if (edit != nullptr) {
		edit->~ReversibleEdit();
		delugeDealloc(edit);
	}
}

namespace {

/// @return Whether @p step already holds an inverse that edits keyed @p key merge into.
bool holds_merge_key(const Action& step, MergeKey key) {
	for (const Consequence* consequence = step.firstConsequence; consequence != nullptr;
	     consequence = consequence->next) {
		if (consequence->type == Consequence::CONSEQUENCE_EDIT
		    && static_cast<const ConsequenceEdit*>(consequence)->merge_key() == key) {
			return true;
		}
	}
	return false;
}

/// Applies @p edit and records its inverse in @p step; the caller holds the dispatch frame.
Error apply_and_record(Context& ctx, ReversibleEdit& edit, Action* step) {
	std::expected<Inverse, Error> inverse = edit.apply(ctx);
	if (!inverse) {
		return inverse.error();
	}
	if (step == nullptr) {
		return Error::NONE;
	}
	if (const std::optional<MergeKey> key = edit.merge_key(); key && holds_merge_key(*step, *key)) {
		return Error::NONE; // the step's oldest state is the one undo restores
	}
	if (!*inverse) {
		actionLogger.note_record_failed();
		return Error::NONE;
	}
	ConsequenceRecord record = make_consequence<ConsequenceEdit>(std::move(*inverse));
	if (!record) {
		actionLogger.note_record_failed();
		return Error::NONE;
	}
	step->add_consequence(std::move(record));
	return Error::NONE;
}

} // namespace

Error apply(Context& ctx, ReversibleEdit& edit, Action* step) {
	deluge::modulation::LaneOperation operation;   // its lanes published for the render once it is whole
	deluge::modulation::commitRecording(ctx.song); // an Edit sees, and lands after, every value recorded
	return apply_and_record(ctx, edit, step);
}

Error apply(Context& ctx, ReversibleEdit& edit, StepOpening opening, Action** step) {
	deluge::modulation::LaneOperation operation;
	deluge::modulation::commitRecording(ctx.song); // first: committing a take's values can open a step of its own
	const Action* const newest = actionLogger.firstAction[BEFORE];
	Action* const opened = actionLogger.getNewAction(opening.type, opening.addition);
	const Error error = apply_and_record(ctx, edit, opened);
	if (error != Error::NONE && opened != nullptr && opened != newest) {
		actionLogger.drop_newest_step_if_empty(); // the step opened for an edit that changed nothing
	}
	if (step != nullptr) {
		*step = error == Error::NONE ? opened : nullptr;
	}
	return error;
}

} // namespace deluge::edits
