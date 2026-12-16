#include "model/edits/quantize_row.h"

#include "base/error.h"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "util/exceptions.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace deluge::edits {

uint64_t QuantizeRow::merge_scope() const noexcept {
	return row_scope(address_);
}

std::expected<Inverse, Error> QuantizeRow::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	NoteVector current;
	try {
		current = target->row->notes;
	} catch (deluge::exception&) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	// A run starts every turn from its oldest notes: the amount is absolute, not added to the last turn's
	if (ctx.step != nullptr) {
		if (auto* run = static_cast<SetRowNotes*>(run_in_step(*ctx.step, MergeKey::ROW_NOTES, row_scope(address_)))) {
			try {
				target->row->notes = run->notes();
			} catch (deluge::exception&) {
				return std::unexpected(Error::INSUFFICIENT_RAM);
			}
		}
	}
	Inverse inverse = SetRowNotes::for_run(ctx, *target);
	const uint32_t seed = seed_ ^ static_cast<uint32_t>((row_scope(address_) * 0x9E3779B97F4A7C15ULL) >> 32);
	if (const Error error = target->row->quantize(stack, increment_, amount_, seed); error != Error::NONE) {
		target->row->notes.swap(current); // refused: the notes as they were
		return std::unexpected(error);
	}
	target->clip->expectEvent();
	return inverse;
}

void restore_runs_except(Context& ctx, const Action& step, std::span<const project::NoteRowAddress> rows) {
	for (Consequence* consequence = step.firstConsequence; consequence != nullptr; consequence = consequence->next) {
		if (consequence->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		auto* record = static_cast<ConsequenceEdit*>(consequence);
		if (record->merge_key() != MergeKey::ROW_NOTES) {
			continue;
		}
		const auto* run = static_cast<const SetRowNotes*>(record->inverse());
		if (std::ranges::contains(rows, run->address())) {
			continue;
		}
		if (const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, run->address())) {
			try {
				target->row->notes = run->notes();
			} catch (deluge::exception&) {
				continue; // no room: the row keeps the turn, and undo still restores it
			}
			target->clip->expectEvent();
		}
	}
}

} // namespace deluge::edits
