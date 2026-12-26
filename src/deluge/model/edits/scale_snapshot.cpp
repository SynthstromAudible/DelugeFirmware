/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "model/edits/scale_snapshot.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/clip/note_regrouper.h"
#include "model/edits/edit.h"
#include "model/edits/scale_change_request.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

import std.compat;
import deluge.music.core;

namespace deluge::edits {

namespace {

/// The expression set of a row the change merged away, kept under the row's id: the row's pair makes the row again
/// with no set, and the set goes back into it.
struct KeptSet {
	project::NoteRowId id;
	ParamManagerForTimeline params;
};

/// A melodic clip as the snapshot keeps it: what no record holds.
struct ClipState {
	uint32_t clip_id;
	int32_t y_scroll;
	/// The scroll the change left. Undo's step puts the clip's scroll back before this is restored, so the inverse
	/// takes its scroll from here rather than from the clip.
	int32_t y_scroll_after;
	int32_t colour_offset; ///< A transpose shifts it with the notes.
	std::vector<KeptSet> sets;
	std::vector<DetachedRow> detached; ///< Rows the change takes out, while it runs: their sets go to `sets`.
};

template <class... Ts>
struct Overloaded : Ts... {
	using Ts::operator()...;
};

InstrumentClip* clip_with_id(::Song& song, uint32_t id) {
	for (InstrumentClip* clip : InstrumentClips::everywhere(&song)) {
		if (clip->id() == id) {
			return clip;
		}
	}
	return nullptr;
}

bool is_melodic(const InstrumentClip& clip) {
	return clip.output->type != OutputType::KIT;
}

/// The state of @p clip. Throws deluge::exception when there is no room.
ClipState capture_clip(const InstrumentClip& clip) {
	return {
	    .clip_id = clip.id(),
	    .y_scroll = clip.yScroll,
	    .y_scroll_after = clip.yScroll,
	    .colour_offset = clip.colourOffset(),
	    .sets = {},
	    .detached = {},
	};
}

/// Gives each clip's merged-away rows to its state in the snapshot.
class Keeper final : public DetachedRowsSink {
public:
	explicit Keeper(std::vector<ClipState>& clips) : clips_(clips) {}
	std::vector<DetachedRow>* rows_for(InstrumentClip& clip) override {
		const auto state = std::ranges::find(clips_, clip.id(), &ClipState::clip_id);
		return state != clips_.end() ? &state->detached : nullptr;
	}

private:
	std::vector<ClipState>& clips_;
};

/// @return The clip @p request names (entering scale mode, or nudged), which may not be in scale mode yet.
std::optional<uint32_t> named_clip(const ScaleChangeRequest& request) {
	if (const auto* enter = std::get_if<scale::EnterScaleMode>(&request)) {
		return enter->clip.clip_id;
	}
	if (const auto* nudge = std::get_if<scale::NudgeRows>(&request)) {
		return nudge->clip.clip_id;
	}
	return std::nullopt;
}

/// Applies @p request. @return Error::NONE, or the error with nothing changed.
Error apply_request(::Song& song, const ScaleChangeRequest& request, DetachedRowsSink* sink) {
	return std::visit(Overloaded{
	                      [&](const scale::SetScale& r) {
		                      return song.setScaleNotes(r.target, sink) ? Error::NONE : Error::UNSPECIFIED;
	                      },
	                      [&](const scale::SetPresetScale& r) {
		                      return song.setScale(r.scale, sink).has_value() ? Error::NONE : Error::UNSPECIFIED;
	                      },
	                      [&](const scale::CycleScale&) {
		                      (void)song.cycleThroughScales(sink);
		                      return Error::NONE;
	                      },
	                      [&](const scale::LearnUserScale&) {
		                      const music::PitchClassSet notes = song.anchorsInScaleModeClips(song.project.scale.key);
		                      return song.setScaleNotes(notes, sink) ? Error::NONE : Error::UNSPECIFIED;
	                      },
	                      [&](const scale::RotateMode& r) {
		                      song.rotateMusicalMode(r.steps, 0, sink);
		                      return Error::NONE;
	                      },
	                      [&](const scale::ChangeDegree& r) {
		                      song.changeMusicalMode(r.y_visual_within_octave, r.by, sink);
		                      return Error::NONE;
	                      },
	                      [&](const scale::ChangeRoot& r) {
		                      InstrumentClip* keeping =
		                          r.clip_keeping_scroll ? clip_with_id(song, r.clip_keeping_scroll->clip_id) : nullptr;
		                      song.setRootNote(r.root, keeping);
		                      return Error::NONE;
	                      },
	                      [&](const scale::EnterScaleMode& r) {
		                      InstrumentClip* clip = clip_with_id(song, r.clip.clip_id);
		                      if (clip == nullptr) {
			                      return Error::BUG;
		                      }
		                      clip->set_in_scale_mode(true);
		                      song.setRootNoteForClipEnteringScaleMode(r.root, *clip);
		                      return Error::NONE;
	                      },
	                      [&](const scale::Transpose& r) {
		                      song.transposeAllScaleModeClips(r.amount, r.chromatic, sink);
		                      return Error::NONE;
	                      },
	                      [&](const scale::NudgeRows& r) {
		                      InstrumentClip* clip = clip_with_id(song, r.clip.clip_id);
		                      if (clip == nullptr) {
			                      return Error::BUG;
		                      }
		                      alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		                      auto* stack = setupModelStackWithSong(memory, &song)->addTimelineCounter(clip);
		                      const bool nudged = clip->nudgeNotesVertically(
		                          r.direction, r.by_octave ? VerticalNudgeType::OCTAVE : VerticalNudgeType::ROW, stack,
		                          sink != nullptr ? sink->rows_for(*clip) : nullptr);
		                      return nudged ? Error::NONE : Error::UNSPECIFIED; // out of range: nothing changed
	                      },
	                  },
	                  request);
}

} // namespace

struct ScaleSnapshot::Held {
	music::Key key;
	music::PitchClassSet user_scale;
	/// The key and user scale the change left, which the inverse puts back: this record is what undoes the song's scale
	/// mode, as no undo step holds a copy of it.
	music::Key key_after;
	music::PitchClassSet user_scale_after;
	std::vector<ClipState> clips;
	/// Whether restoring puts the kept sets into their rows, made again by the step's pairs first (an undo of the
	/// change), or takes them out of rows the pairs then drop (its redo).
	bool sets_in = true;

	/// The key and the clips a scale change can touch: the given ones when @p only is set, else every melodic clip in
	/// scale mode and the one @p also names (a clip entering scale mode, or one nudged). Throws deluge::exception when
	/// there is no room.
	static std::unique_ptr<Held> capture(::Song& song, const std::vector<ClipState>* only,
	                                     std::optional<uint32_t> also = std::nullopt) {
		auto held = std::make_unique<Held>();
		held->key = song.project.scale.key;
		held->user_scale = song.project.scale.user_scale_notes;
		held->key_after = held->key;
		held->user_scale_after = held->user_scale;
		for (InstrumentClip* clip : InstrumentClips::everywhere(&song)) {
			if (!is_melodic(*clip)) {
				continue;
			}
			const bool wanted = only != nullptr
			                        ? std::ranges::find(*only, clip->id(), &ClipState::clip_id) != only->end()
			                        : clip->isScaleModeClip() || also == clip->id();
			if (wanted) {
				held->clips.push_back(capture_clip(*clip));
			}
		}
		return held;
	}

	/// Keeps each clip's merged-away rows' sets, under the ids the rows held; the rest of each row is its pair's.
	void keep_sets() {
		for (ClipState& state : clips) {
			for (DetachedRow& gone : state.detached) {
				if (gone.id) {
					state.sets.push_back({.id = *gone.id, .params = std::move(gone.row.paramManager)});
				}
			}
			state.detached = {};
		}
	}

	/// Drops the clips the song still has as recorded.
	void prune(const ::Song& song) {
		std::erase_if(clips, [&](const ClipState& state) {
			const InstrumentClip* clip = clip_with_id(const_cast<::Song&>(song), state.clip_id);
			return clip != nullptr && state.y_scroll == clip->yScroll && state.colour_offset == clip->colourOffset()
			       && state.sets.empty();
		});
	}
};

ScaleSnapshot::ScaleSnapshot(std::unique_ptr<Held> held) noexcept : held_(std::move(held)) {
}
ScaleSnapshot::ScaleSnapshot(ScaleSnapshot&& other) noexcept = default;
ScaleSnapshot& ScaleSnapshot::operator=(ScaleSnapshot&& other) noexcept = default;
ScaleSnapshot::~ScaleSnapshot() = default;

std::expected<std::optional<ScaleSnapshot>, Error> ScaleSnapshot::record(Context& ctx,
                                                                         const ScaleChangeRequest& request) {
	std::unique_ptr<Held> held;
	try {
		held = Held::capture(ctx.song, nullptr, named_clip(request));
	} catch (deluge::exception&) {
		held.reset(); // the change is still made, with no undo
	}
	std::optional<Keeper> keeper;
	if (held) {
		keeper.emplace(held->clips);
	}
	const Error error = apply_request(ctx.song, request, keeper ? &*keeper : nullptr);
	if (error != Error::NONE) {
		return std::unexpected(error);
	}
	if (!held) {
		return std::optional<ScaleSnapshot>{};
	}
	held->key_after = ctx.song.project.scale.key;
	held->user_scale_after = ctx.song.project.scale.user_scale_notes;
	for (ClipState& state : held->clips) {
		if (const InstrumentClip* clip = clip_with_id(ctx.song, state.clip_id)) {
			state.y_scroll_after = clip->yScroll;
		}
	}
	held->keep_sets();
	held->prune(ctx.song);
	return std::optional<ScaleSnapshot>{ScaleSnapshot{std::move(held)}};
}

bool ScaleSnapshot::follows_pairs() const noexcept {
	return held_ && held_->sets_in
	       && std::ranges::any_of(held_->clips, [](const ClipState& state) { return !state.sets.empty(); });
}

bool ScaleSnapshot::leads_pairs() const noexcept {
	return held_ && !held_->sets_in
	       && std::ranges::any_of(held_->clips, [](const ClipState& state) { return !state.sets.empty(); });
}

void ScaleSnapshot::put_back_mode(::Song& song) const {
	song.project.scale.key.mode = held_->key.mode;
}

std::optional<ScaleSnapshot> ScaleSnapshot::restore(Context& ctx) && {
	::Song& song = ctx.song;
	std::unique_ptr<Held> inverse;
	try {
		inverse = Held::capture(song, &held_->clips);
		for (ClipState& state : inverse->clips) {
			const auto was = std::ranges::find(held_->clips, state.clip_id, &ClipState::clip_id);
			state.sets.reserve(was != held_->clips.end() ? was->sets.size() : 0);
		}
	} catch (deluge::exception&) {
		inverse.reset(); // restored anyway, with no way back
	}

	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStack* songStack = setupModelStackWithSong(memory, &song);
	for (ClipState& state : held_->clips) {
		InstrumentClip* clip = clip_with_id(song, state.clip_id);
		if (clip == nullptr) {
			continue;
		}
		clip->stopAllNotesPlaying(songStack->addTimelineCounter(clip));
		ClipState* back = nullptr;
		if (inverse) {
			const auto found = std::ranges::find(inverse->clips, state.clip_id, &ClipState::clip_id);
			back = found != inverse->clips.end() ? &*found : nullptr;
		}
		// Each kept set trades places with its row's: an undo's rows, made again by the pairs, take their sets back;
		// a redo's give them up before the pairs drop the rows. A row that is not there (one made since) has no set
		bool traded = false;
		for (KeptSet& kept : state.sets) {
			NoteRow* row = clip->find_row(kept.id);
			if (row == nullptr) {
				continue;
			}
			{
				model::RecordOperation operation{song};
				std::swap(row->paramManager, kept.params);
			}
			traded = true;
			if (back != nullptr) {
				back->sets.push_back(std::move(kept)); // within what was reserved
			}
		}
		if (traded) {
			ParamCollection::noteSetChanged(); // the rows' players re-point at the next block start
		}
		clip->yScroll = state.y_scroll;
		clip->setColourOffset(state.colour_offset);
		clip->expectEvent();
	}
	song.project.scale.key = held_->key;
	song.project.scale.user_scale_notes = held_->user_scale;

	if (!inverse) {
		return std::nullopt;
	}
	// Restoring the inverse puts back the key and the scrolls this snapshot's change left, and records the ones it
	// restored
	inverse->key = held_->key_after;
	inverse->user_scale = held_->user_scale_after;
	inverse->key_after = held_->key;
	inverse->user_scale_after = held_->user_scale;
	inverse->sets_in = !held_->sets_in;
	for (ClipState& back : inverse->clips) {
		if (const auto was = std::ranges::find(held_->clips, back.clip_id, &ClipState::clip_id);
		    was != held_->clips.end()) {
			back.y_scroll = was->y_scroll_after;
			back.y_scroll_after = was->y_scroll;
		}
	}
	inverse->prune(song);
	return ScaleSnapshot{std::move(inverse)};
}

bool ScaleSnapshot::absorb(ScaleSnapshot&& later) {
	if (!held_ || !later.held_) {
		return false;
	}
	try {
		for (ClipState& theirs : later.held_->clips) {
			const auto mine = std::ranges::find(held_->clips, theirs.clip_id, &ClipState::clip_id);
			if (mine == held_->clips.end()) {
				// Unchanged since this snapshot was taken, or it would be here: as it was then
				held_->clips.push_back(std::move(theirs));
				continue;
			}
			mine->y_scroll_after = theirs.y_scroll_after;
			// A row merged away since this snapshot was taken: its set goes back with the rest (one made since has no
			// row to go back into)
			mine->sets.reserve(mine->sets.size() + theirs.sets.size());
			std::ranges::move(theirs.sets, std::back_inserter(mine->sets));
		}
	} catch (deluge::exception&) {
		return false;
	}
	held_->key_after = later.held_->key_after;
	held_->user_scale_after = later.held_->user_scale_after;
	return true;
}

std::size_t ScaleSnapshot::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this);
	if (!held_) {
		return bytes;
	}
	bytes += sizeof(Held) + held_->clips.capacity() * sizeof(ClipState);
	for (const ClipState& state : held_->clips) {
		bytes += state.sets.capacity() * sizeof(KeptSet);
	}
	return bytes;
}

} // namespace deluge::edits
