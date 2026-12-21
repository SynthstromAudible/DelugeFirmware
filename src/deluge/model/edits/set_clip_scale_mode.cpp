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
#include "model/edits/set_clip_scale_mode.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/clip_view_state.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/scale_mode.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::edits {

Error SetClipScaleMode::apply(Context& ctx) {
	::Clip* clip = ctx.song.clipForId(std::to_underlying(clip_));
	if (clip == nullptr || clip->type != ClipType::INSTRUMENT) {
		return Error::BUG;
	}
	auto& instrument_clip = *static_cast<InstrumentClip*>(clip);
	if (instrument_clip.in_scale_mode() == on_) {
		return Error::NONE;
	}
	if (on_) {
		instrument_clip.set_in_scale_mode(true);
	}
	else {
		adjust_ = model::exit_scale_mode(instrument_clip, ctx.song);
	}
	return Error::NONE;
}

int32_t leave_scale_mode(::Song& song, InstrumentClip& clip) {
	const int32_t scroll = clip.yScroll;
	Context ctx{song, song.project};
	SetClipScaleMode edit{project::ClipId{clip.id()}, false};
	Action* step = nullptr;
	(void)apply(ctx, edit, StepOpening{.type = ActionType::SCALE_CHANGE, .addition = ActionAddition::NOT_ALLOWED},
	            &step);
	// The step opens once the exit has moved the scroll: its undo puts back the scroll from before
	if (step != nullptr) {
		const auto state = std::ranges::find(step->clip_states, project::ClipId{clip.id()},
		                                     &std::pair<project::ClipId, ClipViewState>::first);
		if (state != step->clip_states.end()) {
			state->second.y_scroll[BEFORE] = scroll;
		}
	}
	return edit.adjust();
}

} // namespace deluge::edits
