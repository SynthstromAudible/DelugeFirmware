#include "model/edits/move_notes.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_set.h"
#include "project/lane_records.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/param_address.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::edits {

namespace {

/// @brief A note on its way: which move it is, its values, and its MPE stolen from the source row.
struct Moving {
	size_t move;
	Note note;
	StolenExpression stolen;
};

/// @brief Steals (@p steal) or puts back (!@p steal) the MPE of the note at @p pos on @p stack's row of @p clip, each
///        dimension's lane recorded into @p entries.
/// @return Whether a put-back left nodes out, the note's gap being shorter than what @p stolen holds.
bool move_mpe(Context& ctx, ::InstrumentClip& clip, ModelStackWithNoteRow& stack, int32_t pos, StolenExpression& stolen,
              bool steal, std::vector<LaneEntry>& entries) {
	NoteRow& row = *stack.getNoteRow();
	const std::optional<LaneOwnerSpan> owner = row_owner(ctx.song, clip, row);
	if (row.paramManager.getExpressionParamSet() == nullptr || !owner) {
		return false;
	}
	const int32_t distance = row.getDistanceToNextNote(pos, &stack);
	const int32_t loop_length = stack.getLoopLength();
	std::vector<LaneEntry> recorded =
	    record_lanes(ctx, std::span{&*owner, 1},
	                 [&](const LaneOwnerSpan& /*owner*/, const project::ParamAddress& address,
	                     project::DocAutoParam& lane) -> std::optional<project::LaneRecord> {
		                 if (address.space != project::ParamSpace::EXPRESSION
		                     || address.id.value >= static_cast<uint32_t>(kNumExpressionDimensions)) {
			                 return std::nullopt;
		                 }
		                 const project::LaneFrame frame = lane_play(ctx.song, address).frame;
		                 project::StolenNodes& nodes = stolen.dimensions()[address.id.value];
		                 return steal ? project::steal_recorded(frame, lane, pos, distance, loop_length, &nodes)
		                              : project::insert_stolen_recorded(frame, lane, pos, distance, loop_length, nodes);
	                 });
	std::ranges::move(recorded, std::back_inserter(entries));
	// The stolen nodes' positions are relative to the note; the put-back keeps those before its gap's end
	return !steal && std::ranges::any_of(stolen.dimensions(), [&](const project::StolenNodes& nodes) {
		return std::ranges::any_of(nodes, [&](const ParamNode& node) { return node.pos >= distance; });
	});
}

/// @brief A note's MPE put down on its row (put_down_expression()), its lanes recorded.
class PutDownExpression final : public ReversibleEdit {
public:
	PutDownExpression(project::NoteRowAddress row, int32_t pos, StolenExpression& expression)
	    : row_(row), pos_(pos), expression_(&expression) {}

	/// @return LaneRecords of the row's MPE lanes.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override {
		std::vector<LaneEntry> entries;
		const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, row_);
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack =
		    target ? bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row) : nullptr;
		if (stack == nullptr) {
			*expression_ = {};
			return make_inverse<LaneRecords>(RecordedLanes{});
		}
		target->row->paramManager.ensureExpressionParamSetExists(target->clip->output->type == OutputType::KIT);
		if (!move_mpe(ctx, *target->clip, *stack, pos_, *expression_, false, entries)) {
			*expression_ = {};
		}
		return make_inverse<LaneRecords>(RecordedLanes{std::move(entries), LaneDirection::Undo});
	}
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::NoteRowAddress row_;
	int32_t pos_;
	StolenExpression* expression_;
};

/// @return The row @p to names on @p clip: a named row of the clip, or the row at a pitch; null for none.
NoteRow* destination(Song& song, ::InstrumentClip& clip, const project::RowAddress& to) {
	if (const auto* row = std::get_if<project::NoteRowAddress>(&to)) {
		const std::optional<bridge::RowTarget> target = bridge::row_target(song, *row);
		return target && target->clip == &clip ? target->row : nullptr;
	}
	return clip.getNoteRowForYNote(std::get<project::PitchRow>(to).pitch);
}

} // namespace

bool StolenExpression::empty() const noexcept {
	return std::ranges::all_of(dimensions_, &project::StolenNodes::empty);
}

std::size_t StolenExpression::node_bytes() const noexcept {
	std::size_t bytes = 0;
	for (const project::StolenNodes& stolen : dimensions_) {
		bytes += stolen.capacity() * sizeof(ParamNode);
	}
	return bytes;
}

void put_down_expression(Song& song, const project::NoteRowAddress& row, int32_t pos, Action* step,
                         StolenExpression& expression) {
	if (expression.empty()) {
		return;
	}
	Context ctx{song, song.project};
	PutDownExpression edit{row, pos, expression};
	(void)apply(ctx, edit, step);
}

MoveNotes::~MoveNotes() = default;

std::size_t MoveNotes::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this) + moves_.capacity() * sizeof(NoteMove) + moved_.capacity() * sizeof(MovedNote)
	                    + kept_.capacity() * sizeof(StolenExpression);
	for (const StolenExpression& expression : kept_) {
		bytes += expression.node_bytes();
	}
	return bytes;
}

std::expected<Inverse, Error> MoveNotes::apply(Context& ctx) {
	const project::ClipId clip_id{clip_.clip_id};
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	try {
		moved_.clear();
		moved_.resize(moves_.size());
		kept_.clear();
		kept_.resize(moves_.size());
	} catch (deluge::exception&) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	// A move given a whole MPE keeps it here until its note is taken up; a note that is not there hands it back
	for (size_t m = 0; m < moves_.size(); m++) {
		kept_[m] = std::move(moves_[m].expression);
	}
	// The rows before: every source, and every destination that is there already
	std::vector<project::NoteRowId> ids;
	for (const NoteMove& move : moves_) {
		ids.push_back(move.from.row);
		if (NoteRow* to = move.to ? destination(ctx.song, *clip, *move.to) : nullptr) {
			if (const std::optional<project::NoteRowId> id = to->row_id()) {
				ids.push_back(*id);
			}
		}
	}
	// No room for the snapshot leaves the inverse empty: the move goes ahead and the history is marked broken
	Inverse inverse = SetRowsNotes::of(*clip, ids);
	auto* rows = inverse ? static_cast<SetRowsNotes*>(inverse.get()) : nullptr;

	std::vector<Moving> moving;
	std::vector<LaneEntry> lanes; // each MPE lane's record, in the order taken
	try {
		moving.reserve(moves_.size());
	} catch (deluge::exception&) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	// First, each note's values and MPE, taken from its source row
	for (size_t m = 0; m < moves_.size(); m++) {
		const NoteMove& move = moves_[m];
		const std::optional<bridge::RowTarget> from = bridge::row_target(ctx.song, move.from);
		if (!from) {
			continue;
		}
		Note* note = from->row->notes.tryGet(from->row->notes.firstAtOrAfter(move.pos));
		if (note == nullptr || note->pos != move.pos) {
			continue;
		}
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *from->clip, *from->row);
		if (stack == nullptr) {
			continue;
		}
		Moving& taken = moving.emplace_back(Moving{.move = m, .note = *note});
		(void)move_mpe(ctx, *from->clip, *stack, move.pos, taken.stolen, true, lanes);
		if (!kept_[m].empty()) {
			taken.stolen = std::move(kept_[m]); // the whole MPE an earlier move cut short, in place of what is left
		}
	}
	// Then every note off its source row: not while the rows are walked
	for (const Moving& taken : moving) {
		const NoteMove& move = moves_[taken.move];
		const std::optional<bridge::RowTarget> from = bridge::row_target(ctx.song, move.from);
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = from ? bridge::row_stack_of(memory, ctx.song, *from->clip, *from->row) : nullptr;
		if (stack != nullptr) {
			from->row->deleteNoteByPos(stack, move.pos);
		}
	}
	// Then onto the destination rows, a pitch's made where the clip has none
	for (Moving& taken : moving) {
		const std::optional<project::RowAddress>& where = moves_[taken.move].to;
		if (!where) {
			continue;
		}
		NoteRow* to = destination(ctx.song, *clip, *where);
		if (to == nullptr) {
			const auto* pitch = std::get_if<project::PitchRow>(&*where);
			if (pitch == nullptr) {
				continue;
			}
			{
				model::RecordOperation operation{ctx.song};
				to = clip->make_row_at(pitch->pitch);
			}
			if (to == nullptr) {
				continue;
			}
			if (const std::optional<project::NoteRowId> id = to->row_id(); id && rows != nullptr) {
				rows->add({.id = *id, .y = pitch->pitch, .kit = false, .notes = {}}); // undo empties the row it made
			}
		}
		MovedNote& result = moved_[taken.move];
		result.row = bridge::address_of(*clip, *to);
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *clip, *to);
		if (stack == nullptr) {
			continue;
		}
		const Note& note = taken.note;
		const int32_t length = moves_[taken.move].length.value_or(note.length);
		if (to->attemptNoteAdd(note.pos, length, note.velocity, note.probability, note.iterance, note.fill, stack)
		    == 0) {
			continue;
		}
		result.landed = true;
		if (!taken.stolen.empty()) {
			to->paramManager.ensureExpressionParamSetExists(clip->output->type == OutputType::KIT);
		}
		if (!move_mpe(ctx, *clip, *stack, note.pos, taken.stolen, false, lanes)) {
			taken.stolen = {}; // all of it put down
		}
	}
	// The put-back copies the stolen nodes; what was not all put down goes back to the caller whole
	for (Moving& taken : moving) {
		kept_[taken.move] = std::move(taken.stolen);
	}
	if (rows != nullptr && !lanes.empty()) {
		rows->hold_lanes(RecordedLanes{std::move(lanes), LaneDirection::Undo});
	}
	clip->expectEvent();
	return inverse;
}

} // namespace deluge::edits
