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

/// @return The inverse in @p step that edits keyed @p key merge into, or null.
ReversibleEdit* merge_target(const Action& step, MergeKey key) {
	for (Consequence* consequence = step.firstConsequence; consequence != nullptr; consequence = consequence->next) {
		if (consequence->type == Consequence::CONSEQUENCE_EDIT
		    && static_cast<ConsequenceEdit*>(consequence)->merge_key() == key) {
			return static_cast<ConsequenceEdit*>(consequence)->inverse();
		}
	}
	return nullptr;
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
	if (const std::optional<MergeKey> key = edit.merge_key()) {
		if (ReversibleEdit* target = merge_target(*step, *key)) {
			// The step's oldest state is the one undo restores; the older inverse takes in what it needs of this one
			if (!*inverse || !target->absorb(**inverse)) {
				actionLogger.note_record_failed();
			}
			return Error::NONE;
		}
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
	if (error == Error::NONE && opened == nullptr && opening.break_history_without_step) {
		actionLogger.note_record_failed(); // done with no undo: older steps must not replay onto it
	}
	if (step != nullptr) {
		*step = error == Error::NONE ? opened : nullptr;
	}
	return error;
}

} // namespace deluge::edits
