#include "model/edits/clip_length.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/edits/runtime_follow_ups.h"
#include "model/edits/set_setting.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "project/baselines.h"
#include "project/note_address.h"
#include "project/owner_key.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

extern bool allowResyncingDuringClipLengthChange; // song.cpp: lowered across the undo of a run a lengthening replaces

namespace deluge::edits {

namespace {

/// @return Whether a shortening of @p row's clip to @p length trims @p row: its last note's tail reaches past it.
bool trimmed_by(NoteRow& row, uint32_t length) {
	const Note* last = row.notes.tryGetLast();
	return last != nullptr && last->length > static_cast<int32_t>(length) - last->pos;
}

/// @brief The clip's length set: the data, then the runtime.
void set_length(Context& ctx, ::Clip& clip, uint32_t length, bool may_resync) {
	const uint32_t old_length = clip.loopLength();
	ctx.song.set_clip_length_data(&clip, length);
	runtime::clip_length_changed(ctx.song, clip, old_length, may_resync);
}

/// @brief The lanes a shortening of @p clip to @p length trims, trimmed and recorded: the clip's own, and each row's
///        that wraps at the clip's length (a row with its own length keeps its lanes).
std::optional<RecordedLanes> trim_clip_lanes(Context& ctx, ::Clip& clip, uint32_t length) {
	if (length >= clip.loopLength()) {
		return std::nullopt;
	}
	std::vector<LaneOwnerSpan> owners;
	if (const std::optional<LaneOwnerSpan> own = clip_owner(ctx.song, clip)) {
		owners.push_back(*own);
	}
	if (clip.type == ClipType::INSTRUMENT) {
		auto& instrument_clip = static_cast<::InstrumentClip&>(clip);
		for (int32_t i = 0; i < std::ssize(instrument_clip.noteRows); i++) {
			NoteRow& row = instrument_clip.noteRows[i];
			if (row.loopLengthIfIndependent() != 0) {
				continue;
			}
			if (const std::optional<LaneOwnerSpan> owner = row_owner(ctx.song, instrument_clip, row)) {
				owners.push_back(*owner);
			}
		}
	}
	return trim_lanes(ctx, owners, length);
}

} // namespace

Inverse ClipLengthState::of(::Clip& clip, uint32_t new_length, std::optional<AudioMarker::Which> marker) {
	std::optional<AudioMarker> held_marker;
	if (marker && clip.type == ClipType::AUDIO) {
		const auto& audio = static_cast<const ::AudioClip&>(clip);
		held_marker = AudioMarker{.which = *marker,
		                          .pos = *marker == AudioMarker::Which::START ? audio.sampleHolder.startPos
		                                                                      : audio.sampleHolder.endPos};
	}
	std::vector<Row> rows;
	if (clip.type == ClipType::INSTRUMENT && new_length < clip.loopLength()) {
		auto& instrument_clip = static_cast<::InstrumentClip&>(clip);
		const bool kit = clip.output != nullptr && clip.output->type == OutputType::KIT;
		try {
			for (int32_t i = 0; i < std::ssize(instrument_clip.noteRows); i++) {
				NoteRow& row = instrument_clip.noteRows[i];
				const int32_t own = row.loopLengthIfIndependent();
				const bool reached = own == 0 ? trimmed_by(row, new_length) : own == static_cast<int32_t>(new_length);
				if (!reached) {
					continue;
				}
				const std::optional<project::NoteRowId> id = row.row_id();
				if (!id) {
					return Inverse{}; // a row undo could not name: the history breaks
				}
				rows.push_back(Row{.id = *id,
				                   .y = instrument_clip.getNoteRowId(&row, i),
				                   .kit = kit,
				                   .notes = row.notes,
				                   .own_length = own});
			}
		} catch (deluge::exception&) {
			return Inverse{};
		}
	}
	return make_inverse<ClipLengthState>(project::ClipId{clip.id()}, clip.loopLength(), held_marker, std::move(rows));
}

std::expected<Inverse, Error> ClipLengthState::apply(Context& ctx) {
	::Clip* clip = ctx.song.clipForId(std::to_underlying(clip_));
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	// Every row first: refused, nothing has changed
	for (const Row& row : rows_) {
		const project::NoteRowAddress address{.clip = clip_, .row = row.id};
		if (!bridge::row_target(ctx.song, address)
		    && (row.kit || clip->type != ClipType::INSTRUMENT
		        || static_cast<::InstrumentClip*>(clip)->getNoteRowForYNote(row.y) != nullptr)) {
			return std::unexpected(Error::BUG);
		}
	}
	Inverse before = of(*clip, length_, marker_ ? std::optional{marker_->which} : std::nullopt);
	if (before) {
		static_cast<ClipLengthState&>(*before).merges_ = merges_; // its redo merges as it did
	}
	// A shortening's lanes first, so the length's own trim finds nothing past the end; a lengthening's after it
	std::optional<RecordedLanes> lanes = std::exchange(lanes_, std::nullopt);
	const bool shortening = length_ < clip->loopLength();
	if (lanes && shortening && !lanes->run(ctx)) {
		return std::unexpected(Error::BUG);
	}
	if (marker_ && clip->type == ClipType::AUDIO) {
		auto& audio = static_cast<::AudioClip&>(*clip);
		if (marker_->which == AudioMarker::Which::START) {
			audio.setSampleStartPos(marker_->pos);
		}
		else {
			audio.setSampleEndPos(marker_->pos);
		}
		audio.claimFromPlaybackStart(); // the clusters from the marker put back (main #5392)
	}
	set_length(ctx, *clip, length_, /*may_resync=*/true);
	if (lanes && !shortening && !lanes->run(ctx)) {
		return std::unexpected(Error::BUG);
	}
	// Then the rows, over what a shortening restore trimmed: their notes moved in, their own lengths back
	for (Row& row : rows_) {
		const std::optional<bridge::RowTarget> target =
		    row_or_remade(ctx, project::NoteRowAddress{.clip = clip_, .row = row.id}, row.y, row.kit);
		if (!target) {
			return std::unexpected(Error::BUG);
		}
		// The row's state now goes to the redo, which replays a run exactly: a row an intermediate turn reset or
		// trimmed is not reached again by the run's final length alone
		const int32_t own_now = target->row->loopLengthIfIndependent();
		target->row->notes.swap(row.notes);
		target->row->setLoopLengthIfIndependent(row.own_length);
		target->clip->expectEvent();
		if (before) {
			static_cast<ClipLengthState&>(*before).hold(
			    Row{.id = row.id, .y = row.y, .kit = row.kit, .notes = std::move(row.notes), .own_length = own_now});
		}
	}
	rows_.clear();
	if (before && lanes) {
		static_cast<ClipLengthState&>(*before).hold_lanes(std::move(*lanes));
	}
	return before;
}

Error ClipLengthState::refusal(Context& ctx) const {
	return lanes_ ? lanes_->refusal(ctx) : Error::NONE;
}

void ClipLengthState::keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
                                  const project::DocBaselines& after) {
	if (lanes_) {
		lanes_->keep_values(set, before, after);
	}
}

std::size_t ClipLengthState::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this) + rows_.capacity() * sizeof(Row);
	for (const Row& row : rows_) {
		bytes += row.notes.capacity() * sizeof(Note);
	}
	return bytes + (lanes_ ? lanes_->held_bytes() : 0);
}

uint64_t ClipLengthState::merge_scope() const noexcept {
	return clip_scope(clip_);
}

void ClipLengthState::hold(Row&& row) {
	if (!std::ranges::contains(rows_, row.id, &Row::id)) {
		rows_.push_back(std::move(row));
	}
}

bool ClipLengthState::absorb(ReversibleEdit& newer) {
	auto& later = static_cast<ClipLengthState&>(newer);
	for (Row& row : later.rows_) {
		if (!std::ranges::contains(rows_, row.id, &Row::id)) {
			rows_.push_back(std::move(row));
		}
	}
	if (!marker_) {
		marker_ = later.marker_;
	}
	if (later.lanes_) {
		if (lanes_) {
			lanes_->absorb_newer(std::move(*later.lanes_));
		}
		else {
			lanes_ = std::move(later.lanes_);
		}
	}
	return true;
}

std::expected<Inverse, Error> SetClipLength::apply(Context& ctx) {
	::Clip* clip = ctx.song.clipForId(clip_.clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	Inverse inverse = ClipLengthState::of(*clip, length_, std::nullopt); // empty with no room: the history breaks
	std::optional<RecordedLanes> lanes = trim_clip_lanes(ctx, *clip, length_);
	set_length(ctx, *clip, length_, may_resync_);
	if (inverse && lanes) {
		static_cast<ClipLengthState&>(*inverse).hold_lanes(std::move(*lanes));
	}
	return inverse;
}

uint64_t SetClipLength::merge_scope() const noexcept {
	return clip_scope(project::ClipId{clip_.clip_id});
}

std::expected<Inverse, Error> SetAudioClipLength::apply(Context& ctx) {
	::Clip* clip = ctx.song.clipForId(clip_.clip_id);
	if (clip == nullptr || clip->type != ClipType::AUDIO) {
		return std::unexpected(Error::BUG);
	}
	Inverse inverse = ClipLengthState::of(*clip, length_, marker_ ? std::optional{marker_->which} : std::nullopt);
	if (marker_) {
		// The marker first, through the clip's AUDIO_CLIP row: the length change reads it
		SetSetting move{{project::SettingGroupId::AUDIO_CLIP, clip_},
		                marker_->which == AudioMarker::Which::START ? "startSamplePos" : "endSamplePos",
		                serialization::Value::make_integer(static_cast<int64_t>(marker_->pos))};
		(void)deluge::edits::apply(ctx, move);
		// The clusters from the new start, or playback reads them late (main #5392)
		static_cast<::AudioClip*>(clip)->claimFromPlaybackStart();
	}
	if (clip->loopLength() != length_) {
		std::optional<RecordedLanes> lanes = trim_clip_lanes(ctx, *clip, length_);
		set_length(ctx, *clip, length_, /*may_resync=*/true);
		if (inverse && lanes) {
			static_cast<ClipLengthState&>(*inverse).hold_lanes(std::move(*lanes));
		}
	}
	return inverse;
}

uint64_t SetAudioClipLength::merge_scope() const noexcept {
	return clip_scope(project::ClipId{clip_.clip_id});
}

Error set_recorded_length(Context& ctx, project::ClipId clip, uint32_t length) {
	SetClipLength edit{project::ClipAddress{std::to_underlying(clip)}, length, /*may_resync=*/false};
	return apply(ctx, edit,
	             StepOpening{.type = ActionType::RECORD,
	                         .addition = ActionAddition::ALLOWED,
	                         .owner = playback::current_pass()});
}

bool resume_trimmed_clip_run(Context& ctx, project::ClipId clip) {
	(void)ctx;
	::Action* newest = actionLogger.firstAction[BEFORE];
	if (newest == nullptr || !newest->openForAdditions || newest->type != ActionType::CLIP_LENGTH_DECREASE
	    || run_in_step(*newest, MergeKey::CLIP_LENGTH, clip_scope(clip)) == nullptr) {
		return false;
	}
	allowResyncingDuringClipLengthChange = false; // the run's undo resyncs nothing; the turn after it does
	const bool reverted = actionLogger.revert(BEFORE, false, false);
	allowResyncingDuringClipLengthChange = true;
	return reverted;
}

Error apply_clip_length(Context& ctx, ReversibleEdit& edit, project::ClipId clip, uint32_t new_length, Action** step) {
	if (step != nullptr) {
		*step = nullptr;
	}
	::Clip* found = ctx.song.clipForId(std::to_underlying(clip));
	if (found == nullptr) {
		return Error::BUG;
	}
	const bool resumed = new_length > found->loopLength() && resume_trimmed_clip_run(ctx, clip);
	if (found->loopLength() == new_length) {
		// The resume reached the length: the resync it held back
		if (resumed && playbackHandler.isEitherClockActive()) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			currentPlaybackMode->reSyncClip(setupModelStackWithTimelineCounter(memory, &ctx.song, found));
		}
		return Error::NONE;
	}
	const ActionType type =
	    new_length < found->loopLength() ? ActionType::CLIP_LENGTH_DECREASE : ActionType::CLIP_LENGTH_INCREASE;
	const ::Action* newest = actionLogger.firstAction[BEFORE];
	// A paste being built takes the turn: a lengthening of another clip than the paste's opens a step of its own
	const bool pasting = newest != nullptr && newest->type == ActionType::PATTERN_PASTE;
	const ActionAddition paste_addition = type == ActionType::CLIP_LENGTH_INCREASE && newest != nullptr
	                                              && newest->current_clip != deluge::project::ClipId{found->id()}
	                                          ? ActionAddition::NOT_ALLOWED
	                                          : ActionAddition::ALLOWED;
	const StepOpening opening =
	    pasting ? StepOpening{.type = ActionType::PATTERN_PASTE, .addition = paste_addition}
	            : StepOpening{.type = type, .addition = ActionAddition::ALLOWED, .join_same_scope_only = true};
	return apply(ctx, edit, opening, step);
}

} // namespace deluge::edits
