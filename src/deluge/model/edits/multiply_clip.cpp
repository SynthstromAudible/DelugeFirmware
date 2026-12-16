#include "model/edits/multiply_clip.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

#include <cstddef>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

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
	// The owners and how each repeats, read before the doubling flattens a pingpong
	const std::vector<LaneOwnerSpan> owners = clip_wide_owners(ctx.song, *clip);
	std::vector<bool> pingpongs;
	pingpongs.reserve(owners.size());
	const bool clip_pingpong = clip->sequenceDirectionMode == SequenceDirection::PINGPONG;
	for (const LaneOwnerSpan& owner : owners) {
		bool pingpong = clip_pingpong;
		if (owner.key.owner.kind == project::OwnerId::Kind::NOTE_ROW) {
			if (NoteRow* row = clip->getNoteRowForYNote(owner.key.owner.row)) {
				pingpong = row->sequenceDirectionMode() == SequenceDirection::OBEY_PARENT
				               ? clip_pingpong
				               : row->sequenceDirectionMode() == SequenceDirection::PINGPONG;
			}
		}
		else if (owner.key.owner.kind == project::OwnerId::Kind::DRUM) {
			for (NoteRow& row : clip->noteRows) {
				if (row.drum != nullptr && row.drum->id() && *row.drum->id() == owner.key.owner.id) {
					pingpong = row.sequenceDirectionMode() == SequenceDirection::OBEY_PARENT
					               ? clip_pingpong
					               : row.sequenceDirectionMode() == SequenceDirection::PINGPONG;
				}
			}
		}
		pingpongs.push_back(pingpong);
	}
	std::vector<UnmultiplyClip::RowNotes> rows;
	try {
		rows.reserve(clip->noteRows.size());
		for (NoteRow& row : clip->noteRows) {
			if (const std::optional<project::NoteRowId> id = row.row_id()) {
				rows.push_back({.row = *id, .notes = row.notes, .direction = row.sequenceDirectionMode()});
			}
		}
	} catch (deluge::exception&) {
		rows.clear(); // no room for the snapshot: the inverse is empty, so the history breaks
	}
	const SequenceDirection direction = clip->sequenceDirectionMode;
	const bool snapshot = !rows.empty() || clip->noteRows.empty();
	ctx.song.doubleClipLength(clip);
	// The lanes after the length, so none holds nodes past it on the way
	std::optional<RecordedLanes> lanes;
	if (lanes_) {
		lanes = std::exchange(lanes_, std::nullopt);
		if (!lanes->run(ctx)) {
			return std::unexpected(Error::BUG);
		}
	}
	else {
		lanes = repeat_lanes(
		    ctx, owners, [](const LaneOwnerSpan& owner) { return owner.length * 2; },
		    [&](const LaneOwnerSpan& owner) { return static_cast<bool>(pingpongs[&owner - owners.data()]); });
	}
	if (!snapshot) {
		return Inverse{};
	}
	return make_inverse<UnmultiplyClip>(clip_, std::move(rows), direction, std::move(lanes));
}

std::expected<Inverse, Error> UnmultiplyClip::apply(Context& ctx) {
	InstrumentClip* clip = instrument_clip(ctx.song, clip_);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	// The lanes' repeats first: the halving then finds nothing past the end to trim
	std::optional<RecordedLanes> lanes = std::exchange(lanes_, std::nullopt);
	if (lanes && !lanes->run(ctx)) {
		return std::unexpected(Error::BUG);
	}
	// The notes, as the multiply's own undo always restored them before halving
	for (RowNotes& was : rows_) {
		if (NoteRow* row = clip->find_row(was.row)) {
			row->notes.swap(was.notes);
			row->setSequenceDirectionModeRaw(was.direction);
		}
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &ctx.song, clip);
	ctx.song.setClipLength(clip, clip->loopLength() >> 1);
	clip->halveNoteRowsWithIndependentLength(stack);
	clip->setSequenceDirectionModeRaw(direction_);
	clip->expectEvent();
	if (lanes) {
		return make_inverse<MultiplyClip>(clip_, std::move(*lanes));
	}
	return make_inverse<MultiplyClip>(clip_);
}

std::size_t UnmultiplyClip::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this) + rows_.capacity() * sizeof(RowNotes);
	for (const RowNotes& row : rows_) {
		bytes += row.notes.capacity() * sizeof(Note);
	}
	return bytes + (lanes_ ? lanes_->held_bytes() : 0);
}

} // namespace deluge::edits
