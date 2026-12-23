#include "model/edits/nudge_note.h"

#include "base/error.h"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_changes.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "project/param_address.h"
#include "project/param_edit.h"
#include "project/version_capture.h"

import std.compat;

namespace deluge::edits {

uint64_t NudgeNote::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> NudgeNote::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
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
	InstrumentClip* clip = target->clip;

	// Distance to the next note must be read BEFORE the nudge (it feeds the note-row MPE move below).
	const int32_t distanceTilNext = row->getDistanceToNextNote(intendedPos_, stack);

	const Error error = row->nudgeNotesAcrossAllScreens(intendedPos_, stack, clip->getWrapEditLevel(),
	                                                    offset_); // the clip's wrap editing: a setting of the clip
	if (error != Error::NONE) {
		return std::unexpected(error);
	}

	// The row's lanes and the clip's, held by the step's lane record. The row's MPE moves with the note's region (up to
	// the next note), where there is a next note; every other lane moves its node at the note, where it does not
	// interpolate into it
	const auto nudge_lanes = [&](const LaneOwnerSpan& owner, bool row_level) {
		(void)change_lanes(
		    ctx, std::span{&owner, 1},
		    [&](const LaneOwnerSpan& span, const project::ParamAddress& address, project::DocAutoParam& lane) {
			    if (lane.nodes().empty()) {
				    return false;
			    }
			    if (row_level && distanceTilNext != 0 && address.space == project::ParamSpace::EXPRESSION) {
				    if (!nudgeMPE_) {
					    return false;
				    }
				    note_lane(ctx, address, lane);
				    return project::region_move_changed(lane, intendedPos_, distanceTilNext, offset_, span.length);
			    }
			    if (!nudgeAutomation_) {
				    return false;
			    }
			    note_lane(ctx, address, lane);
			    return project::nudge_changed(lane, intendedPos_, offset_, span.length);
		    });
	};
	if (const std::optional<LaneOwnerSpan> owner = row_owner(ctx.song, *clip, *row)) {
		nudge_lanes(*owner, true);
	}
	if (const std::optional<LaneOwnerSpan> owner = clip_owner(ctx.song, *clip)) {
		nudge_lanes(*owner, false);
	}
	return inverse;
}

} // namespace deluge::edits
