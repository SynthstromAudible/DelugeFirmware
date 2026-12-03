#include "model/edits/multiply_clip.h"

#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "util/exceptions.h"

#include <utility>

namespace deluge::edits {

namespace {

/// The instrument clip @p address names in @p song, or null.
InstrumentClip* instrument_clip(::Song& song, project::ClipAddress address) {
	::Clip* clip = song.clipForId(address.clip_id);
	return clip != nullptr && clip->type == ClipType::INSTRUMENT ? static_cast<InstrumentClip*>(clip) : nullptr;
}

} // namespace

std::expected<Inverse, Error> MultiplyClip::apply(Context& ctx) {
	InstrumentClip* clip = instrument_clip(ctx.song, clip_);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	std::vector<UnmultiplyClip::RowNotes> rows;
	try {
		rows.reserve(clip->noteRows.size());
		for (NoteRow& row : clip->noteRows) {
			if (const std::optional<project::NoteRowId> id = row.row_id()) {
				rows.push_back({.row = *id, .notes = row.notes});
			}
		}
	} catch (deluge::exception&) {
		rows.clear(); // no room for the snapshot: the inverse below is empty, so the history breaks
		NoteRecordsByEdit quiet;
		ctx.song.doubleClipLength(clip, ctx.step);
		return Inverse{};
	}
	Inverse inverse = make_inverse<UnmultiplyClip>(clip_, std::move(rows));
	NoteRecordsByEdit quiet; // the snapshot restores the notes; nothing else in the step is the engine's
	ctx.song.doubleClipLength(clip, ctx.step);
	return inverse;
}

std::expected<Inverse, Error> UnmultiplyClip::apply(Context& ctx) {
	InstrumentClip* clip = instrument_clip(ctx.song, clip_);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	NoteRecordsByEdit quiet;
	// The notes first, as the multiply's own undo always restored them before halving
	for (RowNotes& was : rows_) {
		if (NoteRow* row = clip->find_row(was.row)) {
			row->notes.swap(was.notes);
		}
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &ctx.song, clip);
	ctx.song.setClipLength(clip, clip->loopLength() >> 1, nullptr);
	clip->halveNoteRowsWithIndependentLength(stack);
	clip->expectEvent();
	return make_inverse<MultiplyClip>(clip_);
}

std::size_t UnmultiplyClip::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this) + rows_.capacity() * sizeof(RowNotes);
	for (const RowNotes& row : rows_) {
		bytes += row.notes.capacity() * sizeof(Note);
	}
	return bytes;
}

} // namespace deluge::edits
