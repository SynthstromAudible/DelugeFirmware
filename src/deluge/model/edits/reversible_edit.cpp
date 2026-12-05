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

/// @return The inverse in @p step that edits keyed @p key and scoped @p scope merge into, or null.
ReversibleEdit* merge_target(const Action& step, MergeKey key, uint64_t scope) {
	for (Consequence* consequence = step.firstConsequence; consequence != nullptr; consequence = consequence->next) {
		if (consequence->type == Consequence::CONSEQUENCE_EDIT) {
			auto* record = static_cast<ConsequenceEdit*>(consequence);
			if (record->merge_key() == key && record->merge_scope() == scope) {
				return record->inverse();
			}
		}
	}
	return nullptr;
}

} // namespace

ReversibleEdit* run_in_step(const Action& step, MergeKey key, uint64_t scope) {
	return merge_target(step, key, scope);
}

namespace {

/// Adds @p inverse to @p step as a record of its own; an empty one, or no room, breaks the history.
void add_inverse(Action& step, Inverse inverse) {
	if (!inverse) {
		actionLogger.note_record_failed();
		return;
	}
	ConsequenceRecord record = make_consequence<ConsequenceEdit>(std::move(inverse));
	if (!record) {
		actionLogger.note_record_failed();
		return;
	}
	step.add_consequence(std::move(record));
}

} // namespace

void record_inverse(Action& step, Inverse inverse) {
	if (inverse) {
		if (const std::optional<MergeKey> key = inverse->merge_key()) {
			if (ReversibleEdit* target = merge_target(step, *key, inverse->merge_scope())) {
				if (!target->absorb(*inverse)) {
					actionLogger.note_record_failed();
				}
				return;
			}
		}
	}
	add_inverse(step, std::move(inverse));
}

namespace {

/// @return Whether @p step holds no Edit's inverse but @p only.
bool holds_only(const Action& step, const ReversibleEdit* only) {
	for (Consequence* consequence = step.firstConsequence; consequence != nullptr; consequence = consequence->next) {
		if (consequence->type == Consequence::CONSEQUENCE_EDIT
		    && static_cast<ConsequenceEdit*>(consequence)->inverse() != only) {
			return false;
		}
	}
	return true;
}

/// Applies @p edit and records its inverse in @p step; the caller holds the dispatch frame. With @p may_cancel, a run
/// whose turns now sum to none cancels @p step (undone, with no redo), and @p cancelled says so.
Error apply_and_record(Context& ctx, ReversibleEdit& edit, Action* step, bool may_cancel = false,
                       bool* cancelled = nullptr) {
	Action* const outer_step = ctx.step;
	ctx.step = step;
	std::expected<Inverse, Error> inverse = edit.apply(ctx);
	ctx.step = outer_step;
	if (!inverse) {
		return inverse.error();
	}
	if (step == nullptr) {
		return Error::NONE;
	}
	if (const std::optional<MergeKey> key = edit.merge_key()) {
		if (ReversibleEdit* target = merge_target(*step, *key, edit.merge_scope())) {
			// The step's oldest state is the one undo restores; the older inverse takes in what it needs of this one
			if (!*inverse || !target->absorb(**inverse)) {
				actionLogger.note_record_failed();
				return Error::NONE;
			}
			// A turn and its opposite: the step undoes nothing but what the turns left behind, so it goes, as the
			// views' turns always have. Only the newest step, holding no other edit, and only for a gesture that does
			// not keep the step
			if (may_cancel && edit.cancels_on_return() && target->run_returned()
			    && actionLogger.firstAction[BEFORE] == step && holds_only(*step, target)) {
				if (actionLogger.revert(BEFORE, true, false)) {
					actionLogger.deleteLog(AFTER);
					if (cancelled != nullptr) {
						*cancelled = true;
					}
				}
			}
			return Error::NONE;
		}
	}
	add_inverse(*step, std::move(*inverse));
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
	if (!opening.owner && opening.join_same_scope_only && newest != nullptr && newest->type == opening.type) {
		const std::optional<MergeKey> key = edit.merge_key();
		if (!key || merge_target(*newest, *key, edit.merge_scope()) == nullptr) {
			actionLogger.closeAction(opening.type); // another row's or clip's run: a step of its own
		}
	}
	Action* const opened = opening.owner ? actionLogger.step_for(opening.type, *opening.owner)
	                                     : actionLogger.getNewAction(opening.type, opening.addition, opening.from_menu);
	if (opened == nullptr && opening.require_step) {
		if (step != nullptr) {
			*step = nullptr;
		}
		return Error::UNSPECIFIED; // refused: nothing changed
	}
	bool cancelled = false;
	const Error error = apply_and_record(ctx, edit, opened, true, &cancelled);
	if (error != Error::NONE && opened != nullptr && opened != newest && opened == actionLogger.firstAction[BEFORE]) {
		actionLogger.drop_newest_step_if_empty(); // the step opened for an edit that changed nothing
	}
	if (error == Error::NONE && opened == nullptr && opening.break_history_without_step) {
		actionLogger.note_record_failed(); // done with no undo: older steps must not replay onto it
	}
	if (step != nullptr) {
		*step = error == Error::NONE && !cancelled ? opened : nullptr;
	}
	return error;
}

} // namespace deluge::edits
