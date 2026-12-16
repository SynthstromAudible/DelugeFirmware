/*
 * Copyright © 2019-2023 Synthstrom Audible Limited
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

#include "model/consequence/consequence_overdub_begun.h"

#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/consequence/consequence.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "project/topology/ids.h"

#include <cstdint>
#include <utility>

ConsequenceOverdubBegun::ConsequenceOverdubBegun(deluge::project::ClipId clip) : clip_(clip) {
	type = Consequence::OVERDUB_BEGUN;
}

Error ConsequenceOverdubBegun::revert(TimeType time, ModelStack* modelStack) {
	Song& song = *modelStack->song;
	Clip* clip = song.clipForId(std::to_underlying(clip_));
	if (clip == nullptr) {
		return Error::NONE; // the song no longer holds it
	}
	if (time == BEFORE) {
		if (song.getCurrentClip() == clip) {
			song.setCurrentClip(nullptr);
		}
		clip->stopAllNotesPlaying(&song); // MIDI-controlled auditioning, stuck notes
		should_be_active_ = session.deletingClipWhichCouldBeAbandonedOverdub(clip);
		clip->abortRecording();
		clip->setArmState(ArmState::OFF);
		if (clip->soloingInSessionMode) {
			session.unsoloClip(clip);
		}
		return Error::NONE;
	}
	clip->activeIfNoSolo = false; // so it can be toggled on below
	clip->setArmState(ArmState::OFF);
	int32_t clipIndex = song.live.clips.session_clips.getIndexForClip(clip);
	if (should_be_active_ && clipIndex >= 0
	    && !(playbackHandler.playbackState && currentPlaybackMode == &arrangement)) {
		session.toggleClipStatus(clip, &clipIndex, true, 0);
	}
	if (clip->output != nullptr && clip->output->getActiveClip() == nullptr) {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		clip->output->setActiveClip(setupModelStackWithTimelineCounter(memory, &song, clip));
	}
	return Error::NONE;
}
