/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "playback/mode/playback_mode.h"
#include "gui/ui/audio_recorder.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/stem_export/stem_export.h"

PlaybackMode* currentPlaybackMode;

PlaybackMode::PlaybackMode() {
	// TODO Auto-generated constructor stub
}

PlaybackMode::~PlaybackMode() {
	// TODO Auto-generated destructor stub
}

bool PlaybackMode::hasPlaybackActive() {
	return (currentPlaybackMode == this && playbackHandler.playbackState);
}

bool loopingAllowed() {
	return playbackHandler.recording == RecordingMode::OFF && !audioRecorder.isCurrentlyResampling()
	       && !stemExport.processStarted && !playbackHandler.stopOutputRecordingAtLoopEnd;
}

bool loopSongPlaybackAllowed() {
	return runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::EnableLoopSong) && currentSong->loopSong
	       && loopingAllowed();
}
