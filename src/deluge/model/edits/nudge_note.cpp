#include "model/edits/nudge_note.h"

#include "base/error.h"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "project/lane_records.h"
#include "project/param_address.h"
#include "project/param_edit.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <vector>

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
	NoteRow* row = target->row;
	InstrumentClip* clip = target->clip;

	// Distance to the next note must be read BEFORE the nudge (it feeds the note-row MPE move below).
	const int32_t distanceTilNext = row->getDistanceToNextNote(intendedPos_, stack);

	const Error error = row->nudgeNotesAcrossAllScreens(intendedPos_, stack, clip->getWrapEditLevel(),
	                                                    offset_); // the clip's wrap editing: a setting of the clip
	if (error != Error::NONE) {
		return std::unexpected(error);
	}

	// The row's lanes and the clip's, recorded. The row's MPE moves with the note's region (up to the next note), where
	// there is a next note; every other lane moves its node at the note, where it does not interpolate into it
	std::vector<LaneEntry> entries;
	const auto nudge_lanes = [&](const LaneOwnerSpan& owner, bool row_level) {
		std::vector<LaneEntry> recorded = record_lanes(
		    ctx, std::span{&owner, 1},
		    [&](const LaneOwnerSpan& span, const project::ParamAddress& address,
		        project::DocAutoParam& lane) -> std::optional<project::LaneRecord> {
			    if (lane.nodes().empty()) {
				    return std::nullopt;
			    }
			    if (row_level && distanceTilNext != 0 && address.space == project::ParamSpace::EXPRESSION) {
				    return nudgeMPE_ ? project::region_move_recorded(lane, intendedPos_, distanceTilNext, offset_,
				                                                     span.length)
				                     : std::nullopt;
			    }
			    return nudgeAutomation_ ? project::nudge_recorded(lane, intendedPos_, offset_, span.length)
			                            : std::nullopt;
		    });
		std::ranges::move(recorded, std::back_inserter(entries));
	};
	if (const std::optional<LaneOwnerSpan> owner = row_owner(ctx.song, *clip, *row)) {
		nudge_lanes(*owner, true);
	}
	if (const std::optional<LaneOwnerSpan> owner = clip_owner(ctx.song, *clip)) {
		nudge_lanes(*owner, false);
	}
	if (inverse && !entries.empty()) {
		static_cast<SetRowNotes&>(*inverse).hold_lanes(RecordedLanes{std::move(entries), LaneDirection::Undo});
	}
	return inverse;
}

} // namespace deluge::edits
