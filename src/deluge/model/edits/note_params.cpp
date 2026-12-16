#include "model/edits/note_params.h"

#include "base/error.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/edits/row_state.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"

#include <algorithm>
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

using project::NoteParam;
using project::RowParam;

/// @brief The values a turn steps between.
struct Range {
	int32_t min;
	int32_t max;
};

Range note_range(NoteParam param) {
	switch (param) {
	case NoteParam::PROBABILITY:
		return {.min = 1, .max = project::kProbabilityValueCount};
	case NoteParam::ITERANCE:
		return {.min = 0, .max = project::kIterancePresetCount + 1};
	case NoteParam::FILL:
		return {.min = std::to_underlying(project::FillMode::OFF), .max = project::kFillModeCount};
	case NoteParam::VELOCITY:
		break;
	}
	return {.min = 1, .max = 127};
}

Range row_range(RowParam param) {
	switch (param) {
	case RowParam::PROBABILITY:
		return {.min = 1, .max = project::kProbabilityValueCount};
	case RowParam::ITERANCE:
		return {.min = 0, .max = project::kIterancePresetCount + 1};
	case RowParam::FILL:
		break;
	}
	return {.min = std::to_underlying(project::FillMode::OFF), .max = std::to_underlying(project::FillMode::FILL)};
}

/// @brief A param as one detent turns it: a probability's percentage and latch, an iterance's preset index, a fill.
struct Detent {
	int32_t value = 0;
	bool latched = false;
	bool edited = false;
};

/// @brief @p current (a probability, an iterance packed, a fill mode) as a detent turns it.
Detent detent_of(bool iterance, int32_t current) {
	if (iterance) {
		return {.value = project::Iterance::from_packed(current).preset_index()};
	}
	return {.value = current & 127, .latched = (current & 128) != 0};
}

/// @brief The packed iterance a detent shows when it only shows: the preset's (CUSTOM shows its start, 1of1).
int32_t shown_iterance(int32_t current) {
	return project::Iterance::from_preset_index(project::Iterance::from_packed(current).preset_index()).packed();
}

/// @brief One detent of an iterance or a fill (and of a probability when it does not latch) up or down.
void step(Detent& d, int32_t direction, Range range, bool iterance, bool fill, bool through_custom, bool wraps) {
	if (direction > 0) {
		if (d.value < range.max) {
			if (!iterance || d.value != project::kIterancePresetCount || through_custom) {
				d.value++;
				d.edited = true;
			}
		}
		else if (d.value == range.max && fill && wraps) {
			d.value = range.min;
			d.edited = true;
		}
	}
	else if (d.value > range.min) {
		if (!iterance || d.value != project::kCustomIterancePreset || through_custom) {
			d.value--;
			d.edited = true;
		}
	}
}

/// @brief One note's probability one detent up or down: from a percentage, a detent first latches to equal
///        probabilities before the note (a latch is one more detent).
void step_latching(Detent& d, int32_t direction, Range range, ::InstrumentClip& clip, int32_t pos) {
	const auto exists = [&](int32_t value) {
		return value < range.max && clip.doesProbabilityExist(pos, value, range.max - value);
	};
	if (direction > 0) {
		if (d.value >= range.max) {
			return;
		}
		if (d.latched) {
			d.value++;
			d.latched = false;
		}
		else if (exists(d.value)) {
			d.latched = true;
		}
		else {
			d.value++;
		}
		d.edited = true;
	}
	else if (d.value > range.min || d.latched) {
		if (d.latched) {
			d.latched = false;
		}
		else {
			d.value--;
			d.latched = exists(d.value);
		}
		d.edited = true;
	}
}

int32_t note_value(Note& note, NoteParam param) {
	switch (param) {
	case NoteParam::PROBABILITY:
		return note.getProbability();
	case NoteParam::ITERANCE:
		return static_cast<int32_t>(note.getIterance().packed());
	case NoteParam::FILL:
		return note.getFill();
	case NoteParam::VELOCITY:
		break;
	}
	return note.getVelocity();
}

void set_note_value(Note& note, NoteParam param, int32_t value) {
	switch (param) {
	case NoteParam::PROBABILITY:
		note.setProbability(value);
		return;
	case NoteParam::ITERANCE:
		note.setIterance(project::Iterance::from_packed(value));
		return;
	case NoteParam::FILL:
		note.setFill(value);
		return;
	case NoteParam::VELOCITY:
		note.setVelocity(value);
		return;
	}
}

/// @return Whether @p pos is in @p span: the note at it, or one of a square's.
bool in_span(int32_t pos, const project::NoteSpan& span) {
	const auto start = static_cast<int32_t>(span.pos);
	return span.length == 0 ? pos == start : pos >= start && pos - start < static_cast<int32_t>(span.length);
}

/// @return The row @p span is in, when it is @p clip's.
NoteRow* row_of(::InstrumentClip& clip, const project::NoteSpan& span) {
	return span.row.clip == static_cast<project::ClipId>(clip.id()) ? clip.find_row(span.row.row) : nullptr;
}

/// @return The first note @p span reaches in @p row, or null.
Note* first_in(NoteRow& row, const project::NoteSpan& span) {
	Note* note = row.notes.tryGet(row.notes.firstAtOrAfter(static_cast<int32_t>(span.pos)));
	return note != nullptr && in_span(note->pos, span) ? note : nullptr;
}

/// @brief Calls @p write on the note at @p pos and on its copies on every other screen the clip's wrap editing spans.
template <typename Write>
void for_each_copy(NoteRow& row, int32_t loop_length, uint32_t wrap, int32_t pos, Write&& write) {
	if (row.notes.empty() || wrap == 0) {
		return;
	}
	const uint32_t first = static_cast<uint32_t>(pos) % wrap;
	const uint32_t screens = static_cast<uint32_t>(loop_length - 1) / wrap + 1;
	for (uint32_t screen = 0; screen < screens; screen++) {
		const auto at = static_cast<int32_t>(first + screen * wrap);
		Note* note = row.notes.tryGet(row.notes.firstAtOrAfter(at));
		if (note != nullptr && note->pos == at) {
			write(*note);
		}
	}
}

/// @brief The inverse of a turn that joins a run already in @p step under @p key and @p scope: the run keeps its
///        oldest state, so this turn needs no snapshot of its own (the step discards it as it merges).
/// @return That stand-in, or an empty Inverse when no such run is open.
Inverse merging_stub(const Context& ctx, project::ClipId clip, MergeKey key, uint64_t scope) {
	if (ctx.step == nullptr || run_in_step(*ctx.step, key, scope) == nullptr) {
		return Inverse{};
	}
	Inverse stub = make_inverse<SetRowsNotes>(project::ClipAddress{std::to_underlying(clip)});
	if (stub) {
		static_cast<SetRowsNotes&>(*stub).merges_as(key, scope);
	}
	return stub;
}

uint64_t mix(uint64_t hash, uint64_t value) {
	return (hash ^ value) * 1099511628211ULL;
}

/// @return The merge scope of a note edit on the rows @p rows of the clip @p clip: the same for the same rows.
uint64_t rows_scope(project::ClipId clip, std::vector<uint32_t> rows) {
	std::ranges::sort(rows);
	const auto [first, last] = std::ranges::unique(rows);
	rows.erase(first, last);
	uint64_t hash = mix(14695981039346656037ULL, std::to_underlying(clip));
	for (const uint32_t row : rows) {
		hash = mix(hash, row);
	}
	return hash;
}

} // namespace

std::optional<NoteParamTurn> note_param_turn(::InstrumentClip& clip, std::span<const project::NoteSpan> notes,
                                             const project::NoteParamChange& change, bool changes) {
	if (change.param == NoteParam::VELOCITY) {
		return std::nullopt;
	}
	// The note a turn starts from: the one note, or the leftmost of several
	Note* from = nullptr;
	for (const project::NoteSpan& span : notes) {
		NoteRow* row = row_of(clip, span);
		Note* note = row != nullptr ? first_in(*row, span) : nullptr;
		if (note != nullptr && (from == nullptr || note->pos < from->pos)) {
			from = note;
		}
	}
	if (from == nullptr) {
		return std::nullopt;
	}
	const bool single = notes.size() == 1 && notes.front().length == 0;
	return note_value_turn(clip, note_value(*from, change.param), from->pos, single, change, changes);
}

std::optional<NoteParamTurn> note_value_turn(::InstrumentClip& clip, int32_t current, int32_t pos, bool single,
                                             const project::NoteParamChange& change, bool changes) {
	if (change.param == NoteParam::VELOCITY) {
		return std::nullopt;
	}
	const bool iterance = change.param == NoteParam::ITERANCE;
	const bool fill = change.param == NoteParam::FILL;
	const bool probability = change.param == NoteParam::PROBABILITY;
	const Range range = note_range(change.param);
	NoteParamTurn turn{.leftmost = pos};

	if (!changes) {
		const Detent d = detent_of(iterance, current);
		turn.shown = iterance ? shown_iterance(current) : d.value;
		turn.latched = probability && d.latched;
		turn.value = current;
		return turn;
	}
	if (change.iterance.has_value()) {
		turn.value = static_cast<int32_t>(change.iterance->packed());
		turn.shown = turn.value;
		return turn;
	}
	if (change.offset == 0) {
		return std::nullopt;
	}
	const int32_t direction = change.offset > 0 ? 1 : -1;
	Detent d = detent_of(iterance, current);
	if (single && probability) {
		step_latching(d, direction, range, clip, pos);
	}
	else {
		step(d, direction, range, iterance, fill, change.through_custom, change.wraps);
		if (probability && d.edited) {
			d.latched = false; // several notes turned leave the leftmost's latch
		}
	}
	if (iterance) {
		turn.value = d.edited ? static_cast<int32_t>(project::Iterance::from_preset_index(d.value).packed()) : current;
		turn.shown = turn.value;
		return turn;
	}
	turn.value = probability && d.latched ? d.value | 128 : d.value;
	turn.latched = probability && d.latched;
	turn.shown = single ? turn.value : d.value;
	turn.latch_others = probability && !single && d.value < range.max;
	return turn;
}

int32_t row_param_turn(int32_t current, const project::RowParamChange& change, bool changes) {
	const bool iterance = change.param == RowParam::ITERANCE;
	if (!changes) {
		return iterance ? shown_iterance(current) : current & 127;
	}
	if (change.iterance.has_value()) {
		return static_cast<int32_t>(change.iterance->packed());
	}
	if (change.offset == 0) {
		return current;
	}
	Detent d = detent_of(iterance, current);
	step(d, change.offset > 0 ? 1 : -1, row_range(change.param), iterance, change.param == RowParam::FILL,
	     change.through_custom, change.wraps);
	if (iterance) {
		return d.edited ? static_cast<int32_t>(project::Iterance::from_preset_index(d.value).packed()) : current;
	}
	return d.value;
}

int32_t row_param_value(const ::NoteRow& row, project::RowParam param) {
	switch (param) {
	case RowParam::PROBABILITY:
		return row.probabilityValue;
	case RowParam::ITERANCE:
		return static_cast<int32_t>(row.iteranceValue.packed());
	case RowParam::FILL:
		break;
	}
	return row.fillValue;
}

SetNoteParams::SetNoteParams(std::span<const project::NoteSpan> notes, project::NoteParamChange change)
    : notes_(notes.begin(), notes.end()), change_(change) {
}

std::expected<Inverse, Error> SetNoteParams::apply(Context& ctx) {
	if (notes_.empty()) {
		return std::unexpected(Error::BUG);
	}
	const project::ClipId clip_id = notes_.front().row.clip;
	if (!std::ranges::all_of(notes_, [&](const project::NoteSpan& span) { return span.row.clip == clip_id; })) {
		return std::unexpected(Error::BUG); // one clip's notes
	}
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	std::optional<NoteParamTurn> turn;
	if (change_.param != NoteParam::VELOCITY) {
		turn = note_param_turn(*clip, notes_, change_);
		if (!turn) {
			return std::unexpected(Error::BUG); // no note to turn
		}
	}
	Inverse inverse = merging_stub(ctx, clip_id, MergeKey::NOTE_PARAMS, merge_scope());
	if (!inverse) {
		std::vector<project::NoteRowId> rows;
		for (const project::NoteSpan& span : notes_) {
			rows.push_back(span.row.row);
		}
		inverse = SetRowsNotes::of(*clip, rows);
		if (inverse) {
			static_cast<SetRowsNotes&>(*inverse).merges_as(MergeKey::NOTE_PARAMS, merge_scope());
		}
	}

	const uint32_t wrap = clip->getWrapEditLevel();
	for (const project::NoteSpan& span : notes_) {
		NoteRow* row = row_of(*clip, span);
		if (row == nullptr) {
			continue;
		}
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *clip, *row);
		if (stack == nullptr) {
			continue;
		}
		const int32_t loop_length = stack->getLoopLength();
		// The span's notes, by position: a write never moves a note
		std::vector<int32_t> positions;
		for (int32_t i = row->notes.firstAtOrAfter(static_cast<int32_t>(span.pos));
		     i < std::ssize(row->notes) && in_span(row->notes[i].pos, span); i++) {
			positions.push_back(row->notes[i].pos);
		}
		for (const int32_t pos : positions) {
			if (!turn) {
				for_each_copy(*row, loop_length, wrap, pos, [&](Note& note) {
					note.setVelocity(std::clamp<int32_t>(note.getVelocity() + change_.offset, 1, 127));
				});
				continue;
			}
			const int32_t value = turn->latch_others && pos != turn->leftmost ? turn->value | 128 : turn->value;
			for_each_copy(*row, loop_length, wrap, pos,
			              [&](Note& note) { set_note_value(note, change_.param, value); });
		}
	}
	return inverse;
}

std::size_t SetNoteParams::memory_bytes() const noexcept {
	return sizeof(*this) + notes_.capacity() * sizeof(project::NoteSpan);
}

std::optional<MergeKey> SetNoteParams::merge_key() const noexcept {
	return MergeKey::NOTE_PARAMS;
}

uint64_t SetNoteParams::merge_scope() const noexcept {
	std::vector<uint32_t> rows;
	for (const project::NoteSpan& span : notes_) {
		rows.push_back(std::to_underlying(span.row.row));
	}
	return rows_scope(notes_.empty() ? project::ClipId{} : notes_.front().row.clip, std::move(rows));
}

std::expected<Inverse, Error> SetNoteVelocities::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, row_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	Inverse inverse = merging_stub(ctx, row_.clip, MergeKey::NOTE_PARAMS, merge_scope());
	if (!inverse) {
		const project::NoteRowId ids[] = {row_.row};
		inverse = SetRowsNotes::of(*target->clip, ids);
		if (inverse) {
			static_cast<SetRowsNotes&>(*inverse).merges_as(MergeKey::NOTE_PARAMS, merge_scope());
		}
	}
	alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const int32_t loop_length = stack->getLoopLength();
	const uint32_t wrap = target->clip->getWrapEditLevel();
	for (const Entry& entry : entries_) {
		for_each_copy(*target->row, loop_length, wrap, entry.pos,
		              [&](Note& note) { note.setVelocity(std::clamp<int32_t>(entry.velocity, 1, 127)); });
	}
	return inverse;
}

std::size_t SetNoteVelocities::memory_bytes() const noexcept {
	return sizeof(*this) + entries_.capacity() * sizeof(Entry);
}

uint64_t SetNoteVelocities::merge_scope() const noexcept {
	return rows_scope(row_.clip, {std::to_underlying(row_.row)});
}

SetRowParams::SetRowParams(project::RowAddress row, project::RowParamChange change) : row_(row), change_(change) {
	if (const auto* named = std::get_if<project::NoteRowAddress>(&row_)) {
		scope_ = rows_scope(named->clip, {std::to_underlying(named->row)});
	}
}

std::expected<Inverse, Error> SetRowParams::apply(Context& ctx) {
	const project::ClipId clip_id = std::visit([](const auto& row) { return row.clip; }, row_);
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	Inverse inverse;
	bool made = false;
	std::optional<project::NoteRowAddress> address;
	if (const auto* named = std::get_if<project::NoteRowAddress>(&row_)) {
		address = *named;
	}
	else {
		const int16_t pitch = std::get<project::PitchRow>(row_).pitch;
		::NoteRow* row = clip->getNoteRowForYNote(pitch);
		if (row == nullptr) {
			// The row a pitch's change makes is a structural write: the records and the render's table take it at once
			{
				model::RecordOperation operation{ctx.song};
				row = clip->make_row_at(pitch);
			}
			if (row == nullptr) {
				return std::unexpected(Error::INSUFFICIENT_RAM);
			}
			made = true;
			address = bridge::address_of(*clip, *row);
			if (address) {
				inverse = SetRowState::absent(*address, pitch); // no room: empty, the history marked broken
			}
		}
		else {
			address = bridge::address_of(*clip, *row);
		}
	}
	const std::optional<bridge::RowTarget> target = address ? bridge::row_target(ctx.song, *address) : std::nullopt;
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	scope_ = rows_scope(address->clip, {std::to_underlying(address->row)});
	if (!made) {
		// A row that was there: a run on it already open keeps its oldest state; otherwise this turn's state is it
		inverse = merging_stub(ctx, address->clip, MergeKey::ROW_PARAMS, scope_);
		if (!inverse) {
			inverse = SetRowState::of(*target);
			if (inverse) {
				static_cast<SetRowState&>(*inverse).merges_as(MergeKey::ROW_PARAMS, scope_);
			}
		}
	}
	else if (inverse) {
		static_cast<SetRowState&>(*inverse).merges_as(MergeKey::ROW_PARAMS, scope_); // the made row's absence
	}

	NoteRow& row = *target->row;
	const project::RowParamChange& change = change_;
	const int32_t value = row_param_turn(row_param_value(row, change.param), change);
	switch (change.param) {
	case RowParam::PROBABILITY:
		row.probabilityValue = static_cast<uint8_t>(value);
		for (Note& note : row.notes) {
			note.setProbability(value);
		}
		break;
	case RowParam::ITERANCE:
		row.iteranceValue = project::Iterance::from_packed(value);
		for (Note& note : row.notes) {
			note.setIterance(row.iteranceValue);
		}
		break;
	case RowParam::FILL:
		row.fillValue = static_cast<uint8_t>(value);
		for (Note& note : row.notes) {
			note.setFill(value);
		}
		break;
	}
	return inverse;
}

std::size_t SetRowParams::memory_bytes() const noexcept {
	return sizeof(*this);
}

std::optional<MergeKey> SetRowParams::merge_key() const noexcept {
	return MergeKey::ROW_PARAMS;
}

uint64_t SetRowParams::merge_scope() const noexcept {
	return scope_;
}

} // namespace deluge::edits
