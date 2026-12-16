#include "model/edits/set_euclidean_events.h"

#include "base/error.h"
#include "definitions.h"
#include "definitions_cxx.hpp" // kDefaultLiftValue
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "project/param_address.h"
#include "util/container/ordered_pos_vector.h"
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>

namespace deluge::edits {

uint64_t SetEuclideanEvents::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> SetEuclideanEvents::apply(Context& ctx) {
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
	InstrumentClip* clip = target->clip;
	// The new notes, made first: the row's go to the snapshot below
	NoteVector newNotes;
	if (newNumNotes_) {
		const Error error = deluge::error_of(newNotes.insertAt(0, newNumNotes_)); // Pre-allocate, so no errors later
		if (error != Error::NONE) {
			return std::unexpected(error);
		}
	}
	for (int32_t n = 0; n < newNumNotes_; n++) {
		Note* note = &newNotes[n];
		note->pos = (uint32_t)(n * numStepsAvailable_) / (uint32_t)newNumNotes_ * squareWidth_;
		note->length = squareWidth_;
		note->probability = row->getDefaultProbability();
		note->velocity = ((Instrument*)clip->output)->defaultVelocity;
		note->lift = kDefaultLiftValue;
		note->iterance = row->getDefaultIterance();
		note->fill = row->getDefaultFill(stack);
	}
	// Just make sure final note isn't too long
	if (newNumNotes_) {
		Note* note = &newNotes[newNumNotes_ - 1];
		const int32_t maxLength = effectiveLength_ - note->pos;
		if (note->length > maxLength) {
			note->length = maxLength;
		}
	}

	Inverse inverse = SetRowNotes::for_run(ctx, *target);
	// The MPE goes with the old notes, recorded
	if (const std::optional<LaneOwnerSpan> owner = row_owner(ctx.song, *clip, *row)) {
		std::optional<RecordedLanes> lanes =
		    clear_lanes(ctx, std::span{&*owner, 1}, [](const project::ParamAddress& address) {
			    return address.space == project::ParamSpace::EXPRESSION;
		    });
		if (inverse && lanes) {
			static_cast<SetRowNotes&>(*inverse).hold_lanes(std::move(*lanes));
		}
	}
	// The dimensions the set does not automate go to 0 as well, as the set's own clear leaves them
	ParamCollectionSummary* mpeParamsSummary = row->paramManager.getExpressionParamSetSummary();
	if (auto* mpeParams = static_cast<ExpressionParamSet*>(mpeParamsSummary->paramCollection)) {
		mpeParams->deleteAllAutomation(
		    stack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(mpeParams, mpeParamsSummary));
	}
	row->notes.swap(newNotes);
#if ENABLE_SEQUENTIALITY_TESTS
	row->notes.testSequentiality("E376");
#endif
	clip->expectEvent(); // play it
	return inverse;
}

} // namespace deluge::edits
