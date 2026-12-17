#include "model/edits/record_note.h"

#include "base/error.h"
#include "libdeluge/system.h"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "project/note_address.h"
#include "util/exceptions.h"
#include "util/structural_edit_probe.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace deluge::edits {

namespace {

/// @return Whether two notes at one position differ in anything a recording write changes.
bool differ(const Note& a, const Note& b) {
	return a.length != b.length || a.velocity != b.velocity || a.lift != b.lift || a.probability != b.probability
	       || !(a.iterance == b.iterance) || a.fill != b.fill || !(a.anchor == b.anchor);
}

/// @return The index of the note at @p pos in @p notes, or -1.
int32_t index_at(NoteVector& notes, int32_t pos) {
	const int32_t i = notes.firstAtOrAfter(pos);
	return i < std::ssize(notes) && notes[i].pos == pos ? i : -1;
}

/// @brief Puts @p note into @p notes at its position.
void insert_note(NoteVector& notes, const Note& note) {
	const int32_t i = notes.insertSorted(note.pos).value_or(-1);
	if (i >= 0) {
		notes[i] = note;
	}
}

/// @return The changes a write made to a row, as RecordedNotes; none with no step to record into or no room.
Inverse recorded(const Context& ctx, project::NoteRowAddress row, const std::optional<NoteVector>& before,
                 const NoteVector& after) {
	if (ctx.step == nullptr || !before) {
		return Inverse{};
	}
	try {
		return make_inverse<RecordedNotes>(row, RecordedNotes::diff(*before, after));
	} catch (deluge::exception&) {
		return Inverse{};
	}
}

/// @return A copy of @p notes to diff against, when there is a step to record into.
std::optional<NoteVector> before_of(const Context& ctx, const NoteVector& notes) {
	if (ctx.step == nullptr) {
		return std::nullopt; // nothing records it: no snapshot (an arrangement take, a menu up)
	}
	try {
		AudioExcludedSection section; // a render-tier write cannot move the array under the copy
		return notes;
	} catch (deluge::exception&) {
		return std::nullopt;
	}
}

} // namespace

std::vector<RecordedNotes::Entry> RecordedNotes::diff(const NoteVector& before, const NoteVector& after) {
	std::vector<Entry> entries;
	int32_t b = 0;
	int32_t a = 0;
	while (b < std::ssize(before) || a < std::ssize(after)) {
		if (a == std::ssize(after) || (b < std::ssize(before) && before[b].pos < after[a].pos)) {
			entries.push_back({.kind = Entry::Kind::REMOVED, .before = before[b++]});
		}
		else if (b == std::ssize(before) || after[a].pos < before[b].pos) {
			entries.push_back({.kind = Entry::Kind::ADDED, .after = after[a++]});
		}
		else {
			if (differ(before[b], after[a])) {
				entries.push_back({.kind = Entry::Kind::CHANGED, .before = before[b], .after = after[a]});
			}
			b++;
			a++;
		}
	}
	return entries;
}

std::expected<Inverse, Error> RecordedNotes::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, row_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	NoteVector& notes = target->row->notes;
	std::vector<Entry> opposite;
	opposite.reserve(entries_.size());
	// Newest first: each entry holds its own values, so none depends on what an earlier undo left in the row
	for (const Entry& entry : entries_) {
		switch (entry.kind) {
		case Entry::Kind::ADDED:
			if (const int32_t i = index_at(notes, entry.after.pos); i >= 0) {
				notes.erase(notes.begin() + i, notes.begin() + i + 1);
			}
			opposite.push_back({.kind = Entry::Kind::REMOVED, .before = entry.after});
			break;
		case Entry::Kind::REMOVED:
			// Put back where nothing is; a note there now is another, which a redo must not take away
			if (index_at(notes, entry.before.pos) < 0) {
				insert_note(notes, entry.before);
				opposite.push_back({.kind = Entry::Kind::ADDED, .after = entry.before});
			}
			break;
		case Entry::Kind::CHANGED:
			// diff() makes a CHANGED only for one position: a moved note is a REMOVED and an ADDED
			if (const int32_t i = index_at(notes, entry.after.pos); i >= 0) {
				notes[i] = entry.before;
			}
			opposite.push_back({.kind = Entry::Kind::CHANGED, .before = entry.after, .after = entry.before});
			break;
		}
	}
	std::ranges::reverse(opposite); // the redo replays them oldest first
	target->clip->expectEvent();
	return make_inverse<RecordedNotes>(row_, std::move(opposite));
}

uint64_t RecordedNotes::merge_scope() const noexcept {
	return row_scope(row_);
}

bool RecordedNotes::absorb(ReversibleEdit& newer) {
	auto& later = static_cast<RecordedNotes&>(newer);
	try {
		entries_.insert(entries_.begin(), std::make_move_iterator(later.entries_.begin()),
		                std::make_move_iterator(later.entries_.end()));
	} catch (deluge::exception&) {
		return false; // no room: the history breaks
	}
	return true;
}

int32_t write_recorded_note_on(NoteRow& row, ModelStackWithNoteRow* stack, int32_t pos, uint8_t velocity,
                               bool reversed) {
	auto* clip = static_cast<::InstrumentClip*>(stack->getTimelineCounter());
	if (reversed) {
		return row.attemptNoteAddReversed(stack, pos, velocity, clip->allowNoteTails(stack));
	}
	return row.attemptNoteAdd(pos, 1, velocity, row.getDefaultProbability(), row.getDefaultIterance(),
	                          row.getDefaultFill(stack), stack);
}

void write_recorded_note_end(NoteRow& row, const RecordedNoteEnd& end, uint8_t lift) {
	NoteVector& notes = row.notes;
	int32_t i = end.index;
	if (end.moves) {
		// A reversed take's wrap moves the note from the row's start to its end, under one section: the render never
		// sees the row a note short
		AudioExcludedSection section;
		deluge::noteStructuralEdit(deluge::StructuralContainer::ORDERED_POS_VECTOR); // the row a note short, guarded
		const Note moved = notes[0];
		notes.erase(notes.begin(), notes.begin() + 1);
		i = std::ssize(notes);
		if (!notes.insertAt(i).has_value()) {
			return;
		}
		notes[i] = moved;
	}
	Note& note = notes[i];
	note.pos = end.new_pos;
	note.setLength(end.length);
	note.setLift(lift);
}

std::expected<Inverse, Error> RecordNoteOn::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, row_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const std::optional<NoteVector> before = before_of(ctx, target->row->notes);
	distance_to_next_ = write_recorded_note_on(*target->row, stack, pos_, velocity_, reversed_);
	return recorded(ctx, row_, before, target->row->notes);
}

uint64_t RecordNoteOn::merge_scope() const noexcept {
	return row_scope(row_);
}

std::expected<Inverse, Error> RecordNoteOff::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, row_);
	if (!target || end_.index >= std::ssize(target->row->notes)) {
		return std::unexpected(Error::BUG);
	}
	const std::optional<NoteVector> before = before_of(ctx, target->row->notes);
	write_recorded_note_end(*target->row, end_, lift_);
	return recorded(ctx, row_, before, target->row->notes);
}

uint64_t RecordNoteOff::merge_scope() const noexcept {
	return row_scope(row_);
}

} // namespace deluge::edits
