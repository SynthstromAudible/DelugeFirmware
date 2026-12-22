/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

/// @file
/// @brief A run of tempo taps: its tempo, and the deadline that ends it. Interaction-tier code, so it runs from SDRAM
///        (`sdram_sources.txt`).

#include "base/notify/dirty_set.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_song_settings.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "runtime/app_loop.h"

import std.compat;

#include "libdeluge/tier.h"

void PlaybackHandler::endTapTempoRunWhenDue() {
	if (tapTempoNumPresses == 0) {
		return;
	}
	const int32_t remaining = static_cast<int32_t>(tapTempoRunEndsAt_ - AudioEngine::audioSampleTimer);
	if (remaining <= 0) {
		tapTempoNumPresses = 0;
		deluge::base::notify::raise(deluge::base::notify::Dirty::TransportLeds); // the blink ends
		return;
	}
	askForTapTempoCheck(remaining);
}

void PlaybackHandler::askForTapTempoCheck(int32_t remainingSamples) {
	// requestAt() is for the interaction tier only: another tier asks for a run now, and the job asks for its own
	// deadline then.
	if (deluge_tier_current() != DELUGE_TIER_INTERACTION) {
		deluge::runtime::appLoop.request(slowJob);
		return;
	}
	// At least 1 ms so a deadline that has not quite passed does not spin; at most 100 ms because the sample clock
	// stops when the render does, so a long wait is read against it again.
	const int32_t ms = std::clamp(remainingSamples / kTapTempoSamplesPerMs, 1, 100);
	deluge::runtime::appLoop.requestAt(slowJob,
	                                   deluge::runtime::nowUs() + static_cast<deluge::runtime::Micros>(ms) * 1000);
}

void PlaybackHandler::tapTempoButtonPress(bool useNormalTapTempoBehaviour) {
	// A second tap on the sample of the last one has no time between it and the run's taps: the tempo it would set is
	// 0, whose inverse divides by zero (`origin/main:src/deluge/model/song/song.cpp`, `setTimePerTimerTick`). The tap
	// is the same tap, so it is not counted.
	if (tapTempoNumPresses != 0 && AudioEngine::audioSampleTimer == tapTempoRunEndsAt_ - kTapTempoRunSamples) {
		return;
	}
	if (tapTempoNumPresses == 0) {
		tapTempoFirstPressTime = AudioEngine::audioSampleTimer;
	}
	else {
		uint64_t totalTimeBetweenBig = (uint64_t)(uint32_t)(AudioEngine::audioSampleTimer - tapTempoFirstPressTime)
		                               << 32;
		uint64_t timePerQuarterNoteBig = totalTimeBetweenBig / tapTempoNumPresses;

		int16_t magnitudeChange = clock_.inside_world_tick_magnitude() + 3;

		if (magnitudeChange >= 0) {
			timePerQuarterNoteBig >>= magnitudeChange;
		}
		else {
			timePerQuarterNoteBig <<= (-magnitudeChange);
		}
		// timePerQuarterNote no longer represents quarter notes, but 3-ticks's

		if (useNormalTapTempoBehaviour || (tapTempoNumPresses > 2)) {
			// Each tap's tempo a step of its own. Put the fraction in the middle; it's more likely to be accurate
			// since we've been rounding down
			const uint64_t tapped = timePerQuarterNoteBig / 3;
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::SetSongSettings tap{[tapped](Song& song) { song.setTimePerTimerTick(tapped); }};
			(void)deluge::edits::apply(ctx, tap,
			                           {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::NOT_ALLOWED});
			actionLogger.closeAction(ActionType::TEMPO_CHANGE); // Don't allow next action to add to this one

			commandDisplayTempo();
		}
	}
	tapTempoNumPresses++;
	deluge::base::notify::raise(deluge::base::notify::Dirty::TransportLeds); // the blink starts or restarts

	tapTempoRunEndsAt_ = AudioEngine::audioSampleTimer + kTapTempoRunSamples;
	askForTapTempoCheck(kTapTempoRunSamples);
}
