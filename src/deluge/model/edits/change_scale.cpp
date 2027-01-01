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

#include "model/edits/change_scale.h"

#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/write_recorder.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "project/param_address.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.music.core;

namespace deluge::edits {

namespace {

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

/// @return The melodic clips @p request can touch: each in scale mode, and the one it names.
std::vector<InstrumentClip*> touched_clips(::Song& song, const ScaleChangeRequest& request) {
	const std::optional<uint32_t> also = named_clip(request);
	std::vector<InstrumentClip*> clips;
	for (InstrumentClip* clip : InstrumentClips::everywhere(&song)) {
		if (clip->output->type != OutputType::KIT && (clip->isScaleModeClip() || also == clip->id())) {
			clips.push_back(clip);
		}
	}
	return clips;
}

/// @brief Notes every lane of each row of @p clips that holds an expression set: a row the change merges away is
///        gone before the transaction could note its lanes, and its lanes' pairs make its set again on undo.
void note_row_lanes(::Song& song, const std::vector<InstrumentClip*>& clips) {
	for (InstrumentClip* clip : clips) {
		for (NoteRow& row : clip->noteRows) {
			if (const std::optional<LaneOwnerSpan> owner = row_owner(song, *clip, row)) {
				for_each_lane(song, owner->key, [&](const project::ParamAddress& address, project::DocAutoParam&) {
					song.project.note_lane_as_is(address, recorder());
				});
			}
		}
	}
}

/// Applies @p request. @return Error::NONE, or the error with nothing changed.
Error apply_request(::Song& song, const ScaleChangeRequest& request) {
	return std::visit(
	    Overloaded{
	        [&](const scale::SetScale& r) { return song.setScaleNotes(r.target) ? Error::NONE : Error::UNSPECIFIED; },
	        [&](const scale::SetPresetScale& r) {
		        return song.setScale(r.scale).has_value() ? Error::NONE : Error::UNSPECIFIED;
	        },
	        [&](const scale::CycleScale&) {
		        (void)song.cycleThroughScales();
		        return Error::NONE;
	        },
	        [&](const scale::LearnUserScale&) {
		        const music::PitchClassSet notes = song.anchorsInScaleModeClips(song.project.scale.key);
		        return song.setScaleNotes(notes) ? Error::NONE : Error::UNSPECIFIED;
	        },
	        [&](const scale::RotateMode& r) {
		        song.rotateMusicalMode(r.steps, 0);
		        return Error::NONE;
	        },
	        [&](const scale::ChangeDegree& r) {
		        song.changeMusicalMode(r.y_visual_within_octave, r.by);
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
		        song.transposeAllScaleModeClips(r.amount, r.chromatic);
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
		            r.direction, r.by_octave ? VerticalNudgeType::OCTAVE : VerticalNudgeType::ROW, stack);
		        return nudged ? Error::NONE : Error::UNSPECIFIED; // out of range: nothing changed
	        },
	    },
	    request);
}

/// A melodic clip's scroll before the change.
struct ClipScroll {
	project::ClipId clip;
	int32_t y_scroll;
};

} // namespace

Error ChangeScale::apply(Context& ctx) {
	note_row_lanes(ctx.song, touched_clips(ctx.song, request_));
	const Error error = apply_request(ctx.song, request_);
	if (error == Error::NONE) {
		// The rows' pitches, and so their colours, follow the scale and its root
		base::notify::raise(base::notify::Dirty::RowColours);
	}
	return error;
}

Error change_scale(::Song& song, ScaleChangeRequest request) {
	return change_scale(song, std::move(request),
	                    StepOpening{.type = ActionType::SCALE_CHANGE, .addition = ActionAddition::NOT_ALLOWED});
}

Error change_scale(::Song& song, ScaleChangeRequest request, StepOpening opening) {
	std::vector<ClipScroll> scrolls;
	for (InstrumentClip* clip : touched_clips(song, request)) {
		scrolls.push_back({.clip = project::ClipId{clip->id()}, .y_scroll = clip->yScroll});
	}
	const Action* const newest = actionLogger.firstAction[BEFORE];
	Context ctx{song, song.project};
	ChangeScale edit{std::move(request)};
	Action* step = nullptr;
	const Error error = apply(ctx, edit, opening, &step);
	// The step opens once the change has moved the scrolls: its view puts back the scrolls from before. A step joined
	// (a run of transposes) keeps the run's first
	if (step != nullptr && step != newest) {
		for (const ClipScroll& scroll : scrolls) {
			actionLogger.note_clip_y_scroll_before(*step, scroll.clip, scroll.y_scroll);
		}
	}
	return error;
}

} // namespace deluge::edits
