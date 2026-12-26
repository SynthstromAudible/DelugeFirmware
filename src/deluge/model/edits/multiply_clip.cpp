#include "model/edits/multiply_clip.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/lane_changes.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/version_capture.h"

import std.compat;

namespace deluge::edits {

namespace {

/// The instrument clip @p address names in @p song, or null.
InstrumentClip* instrument_clip(::Song& song, project::ClipAddress address) {
	::Clip* clip = song.clipForId(address.clip_id);
	return clip != nullptr && clip->type == ClipType::INSTRUMENT ? static_cast<InstrumentClip*>(clip) : nullptr;
}

} // namespace

std::expected<Inverse, Error> MultiplyClip::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
	// The length and direction its own inverse undoes: no pair of the clip's fields beside it
	const project::ShieldedStores<project::ClipFieldRecords> fields{ctx.model};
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
	const uint32_t length = clip->loopLength();
	const SequenceDirection direction = clip->sequenceDirectionMode;
	ctx.song.doubleClipLength(clip);
	// The lanes after the length, so none holds nodes past it on the way
	(void)repeat_lanes(
	    ctx, owners, [](const LaneOwnerSpan& owner) { return owner.length * 2; },
	    [&](const LaneOwnerSpan& owner) { return static_cast<bool>(pingpongs[&owner - owners.data()]); });
	return make_inverse<ClipLengthAndDirection>(clip_, length, direction);
}

std::expected<Inverse, Error> ClipLengthAndDirection::apply(Context& ctx) {
	InstrumentClip* clip = instrument_clip(ctx.song, clip_);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	Inverse inverse = make_inverse<ClipLengthAndDirection>(clip_, clip->loopLength(), clip->sequenceDirectionMode);
	ctx.song.setClipLength(clip, length_);
	clip->setSequenceDirectionModeRaw(direction_);
	clip->expectEvent();
	return inverse;
}

} // namespace deluge::edits
