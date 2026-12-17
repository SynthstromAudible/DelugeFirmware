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

#include "model/consequence/consequence_audio_clip_set_sample.h"
#include "definitions_cxx.hpp"
#include "io/debug/log.h"
#include "model/clip/audio_clip.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "project/topology/ids.h"
#include "util/notify.h"
#include <cstdint>
#include <utility>

ConsequenceAudioClipSetSample::ConsequenceAudioClipSetSample(AudioClip& clip)
    : clip_(deluge::project::ClipId{clip.id()}), filePathToRevertTo(clip.sampleHolder.filePath.c_str()),
      nameToRevertTo(clip.name), endPosToRevertTo(clip.sampleHolder.endPos) {
}

Error ConsequenceAudioClipSetSample::revert(TimeType time, ModelStack* modelStack) {
	::Clip* found = modelStack->song->clipForId(std::to_underlying(clip_));
	if (found == nullptr || found->type != ClipType::AUDIO) {
		return Error::NONE; // its clip went, and its sample with it
	}
	auto* clip = static_cast<AudioClip*>(found);

	std::string filePathBeforeRevert = clip->sampleHolder.filePath.c_str();
	std::string nameBeforeRevert = clip->name;
	uint64_t endPosBeforeRevert = clip->sampleHolder.endPos;
	// don't keep cached since we undid the set
	clip->unassignVoiceSampleAndFile(true);
	clip->setSampleFilePath(filePathToRevertTo.c_str());
	clip->setName(nameToRevertTo);
	clip->setSampleEndPos(endPosToRevertTo);

	if (filePathToRevertTo.empty()) {

		clip->sampleHolder.setAudioFile(nullptr);

		// Deactivate Clip if it'd otherwise suddenly start recording again
		if (playbackHandler.playbackState && playbackHandler.recording == RecordingMode::NORMAL) {
			clip->activeIfNoSolo = false;
		}
	}
	else {
		Error error = clip->sampleHolder.loadFile(false, false, true);
		if (error != Error::NONE) {
			deluge::base::notify::notice(error); // Rare, shouldn't cause later problems.
		}

		if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(clip)) {
			deluge::playback::MoveSection section{"ConsequenceAudioClipSetSample::revert"};
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

			clip->resumePlayback(modelStackWithTimelineCounter);
		}
	}

	// The clip's sample is another now: a view drawing its waveform starts again.
	clip->notify_content_changed();

	filePathToRevertTo = filePathBeforeRevert;
	nameToRevertTo = nameBeforeRevert;
	endPosToRevertTo = endPosBeforeRevert;

	return Error::NONE;
}
