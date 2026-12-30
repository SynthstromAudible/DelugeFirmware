#include "model/edits/clear_clip.h"

#include "base/error.h"
#include "model/action/action.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_changes.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/version_capture.h"
import std.compat;

namespace deluge::edits {

std::expected<Inverse, Error> ClearClip::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
	Clip* clip = ctx.song.clipForId(address_.clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	// The lanes, held by the step's lane record: the MPE (expression) lanes with the sequence, the rest with the
	// automation
	const std::vector<LaneOwnerSpan> owners = clip_wide_owners(ctx.song, *clip);
	(void)clear_lanes(ctx, owners, [&](const project::ParamAddress& address) {
		return address.space == project::ParamSpace::EXPRESSION ? clearSequenceAndMPE_ : clearAutomation_;
	});
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &ctx.song, clip);
	// The step's row pairs restore the notes and its lane record the lanes; an audio sample records into ctx.step
	clip->clear(ctx.step, stack, clearAutomation_, clearSequenceAndMPE_);
	return Inverse{};
}

std::expected<Inverse, Error> ClearArea::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, project::ClipId{address_.clip_id});
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &ctx.song, clip);
	clip->clearArea(stack, start_, end_);
	return Inverse{};
}

std::expected<Inverse, Error> ClearRowArea::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, row_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const uint32_t screen = every_screen_ ? target->clip->getWrapEditLevel() : target->clip->loopLength();
	target->row->clearArea(start_, length_, stack, screen);
	return Inverse{};
}

} // namespace deluge::edits
