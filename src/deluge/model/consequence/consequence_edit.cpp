#include "model/consequence/consequence_edit.h"

#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"

#include "model/consequence/consequence.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "project/baselines.h"
#include <expected>
#include <optional>
#include <utility>

ConsequenceEdit::ConsequenceEdit(deluge::edits::Inverse inverse) : inverse_(std::move(inverse)) {
	type = Consequence::CONSEQUENCE_EDIT;
}

Error ConsequenceEdit::revert_refusal(Song& song, const deluge::project::Baselines* step_end,
                                      deluge::edits::LaneStates* lane_states,
                                      deluge::edits::RecordStates* record_states) const {
	if (!inverse_) {
		return Error::NONE;
	}
	deluge::edits::Context ctx{.song = song,
	                           .model = song.project,
	                           .step_end = step_end,
	                           .lane_states = lane_states,
	                           .record_states = record_states};
	return inverse_->refusal(ctx);
}

Error ConsequenceEdit::revert(TimeType /*time*/, ModelStack* model_stack) {
	if (!inverse_) {
		return Error::INSUFFICIENT_RAM;
	}
	deluge::edits::Context ctx{*model_stack->song, model_stack->song->project};
	std::expected<deluge::edits::Inverse, Error> next = inverse_->apply(ctx);
	if (!next) {
		return next.error();
	}
	inverse_ = std::move(*next);
	if (!inverse_) {
		// Undone (or redone), with no room to record the way back: the rest of the step still reverts, and the history
		// it can no longer walk is dropped at the next safe point
		actionLogger.note_record_failed();
	}
	return Error::NONE;
}

std::optional<deluge::edits::MergeKey> ConsequenceEdit::merge_key() const noexcept {
	return inverse_ ? inverse_->merge_key() : std::nullopt;
}
