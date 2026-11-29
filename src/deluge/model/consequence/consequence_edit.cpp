#include "model/consequence/consequence_edit.h"

#include "model/model_stack.h"
#include "model/song/song.h"
#include <utility>

ConsequenceEdit::ConsequenceEdit(deluge::edits::Inverse inverse) : inverse_(std::move(inverse)) {
	type = Consequence::CONSEQUENCE_EDIT;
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
	return inverse_ ? Error::NONE : Error::INSUFFICIENT_RAM;
}

std::optional<deluge::edits::MergeKey> ConsequenceEdit::merge_key() const noexcept {
	return inverse_ ? inverse_->merge_key() : std::nullopt;
}
