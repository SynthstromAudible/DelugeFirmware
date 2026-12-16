#include "model/edits/reversible_edit.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "memory/memory_allocator_interface.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/instrument/kit_reconciler.h"
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "project/lane_write_scope.h"
#include "project/version_capture.h"
#include "util/exceptions.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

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

/// @return The inverse in @p step that @p edit (or an inverse) merges into: of its key and scope, and editing what it
/// does; or null.
ReversibleEdit* merge_target(const Action& step, const ReversibleEdit& edit) {
	const std::optional<MergeKey> key = edit.merge_key();
	if (!key) {
		return nullptr;
	}
	const uint64_t scope = edit.merge_scope();
	for (Consequence* consequence = step.firstConsequence; consequence != nullptr; consequence = consequence->next) {
		if (consequence->type == Consequence::CONSEQUENCE_EDIT) {
			auto* record = static_cast<ConsequenceEdit*>(consequence);
			ReversibleEdit* inverse = record->inverse();
			if (record->merge_key() == *key && record->merge_scope() == scope && inverse != nullptr
			    && inverse->same_target(edit)) {
				return inverse;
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

void record_pairs(Action& step, ::Song& song, project::CapturedVersions captured) {
	if (captured.empty()) {
		return;
	}
	// The step's newest record, when it is record pairs, takes these in: the step keeps each record's oldest version
	Consequence* const newest = step.firstConsequence;
	if (newest != nullptr && newest->type == Consequence::CONSEQUENCE_EDIT) {
		ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(newest)->inverse();
		if (inverse != nullptr && inverse->merge_key() == MergeKey::RECORD_PAIRS) {
			try {
				static_cast<RecordPairs*>(inverse)->fold(std::move(captured), song);
			} catch (deluge::exception&) {
				actionLogger.note_record_failed();
			}
			return;
		}
	}
	add_inverse(step, make_inverse<RecordPairs>(std::move(captured), &song));
}

void record_inverse(Action& step, Inverse inverse) {
	if (inverse) {
		if (ReversibleEdit* target = merge_target(step, *inverse)) {
			if (!target->absorb(*inverse)) {
				actionLogger.note_record_failed();
			}
			return;
		}
	}
	add_inverse(step, std::move(inverse));
}

namespace {

/// Applies @p edit and records its inverse in @p step; the caller holds the dispatch frame.
Error apply_and_record(Context& ctx, ReversibleEdit& edit, Action* step) {
	Action* const outer_step = ctx.step;
	ctx.step = step;
	// With no step the history cannot hold the write: a lane it writes clears the history (LaneWrite::Unrecorded)
	// With a step, the owner records the edit replaces are noted; a versioned edit's step holds them as its undo, and
	// any other edit's frame keeps its writes from an outer versioned edit's, its own inverse undoing them
	std::optional<project::VersionCapture> frame;
	if (step != nullptr) {
		frame.emplace(ctx.model, edit.versioned() ? project::VersionCapture::Keeps::Versions
		                                          : project::VersionCapture::Keeps::Nothing);
	}
	std::expected<Inverse, Error> inverse = [&] {
		const project::LaneWriteScope scope{step != nullptr ? project::LaneWrite::Edit
		                                                    : project::LaneWrite::Unrecorded};
		return edit.apply(ctx);
	}();
	project::CapturedVersions captured = frame ? frame->take() : project::CapturedVersions{};
	frame.reset();
	ctx.step = outer_step;
	if (!inverse) {
		return inverse.error();
	}
	if (step == nullptr) {
		if (edit.versioned()) {
			// No step holds what it replaced: a row it took away can come back no more
			ctx.song.live.drum_hibernation.let_go_unheld(ctx.song);
		}
		return Error::NONE;
	}
	if (edit.versioned()) {
		if (*inverse) {
			// An inverse beside the versions (what no record holds) merges as any does, with the one of its kind
			if (ReversibleEdit* target = merge_target(*step, **inverse)) {
				if (!target->absorb(**inverse)) {
					actionLogger.note_record_failed();
				}
			}
			else {
				add_inverse(*step, std::move(*inverse));
			}
		}
		record_pairs(*step, ctx.song, std::move(captured));
		return Error::NONE;
	}
	if (ReversibleEdit* target = merge_target(*step, edit)) {
		// The step's oldest state is the one undo restores; the older inverse takes in what it needs of this one
		if (!*inverse || !target->absorb(**inverse)) {
			actionLogger.note_record_failed();
		}
		return Error::NONE;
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
	if (opening.require_step && !opening.owner && !actionLogger.may_open_step(opening.type, opening.from_menu)) {
		if (step != nullptr) {
			*step = nullptr;
		}
		return Error::UNSPECIFIED; // refused before asking for a step, which would drop what there is to redo
	}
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
	const Error error = apply_and_record(ctx, edit, opened);
	if (error != Error::NONE && opened != nullptr && opened != newest && opened == actionLogger.firstAction[BEFORE]) {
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
