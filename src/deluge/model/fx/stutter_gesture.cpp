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

#include "model/fx/stutter_gesture.h"
#include "base/error.h"
#include "effects/chain_core.h"
#include "effects/state.h"
#include "model/fx/effects_owner.h"
#include "model/fx/song_stutter.h"
#include "model/fx/stutter_ui.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/param_behaviour.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "processing/stem_export/stem_export.h"
#include "project/owner_key.h"
import std.compat;

namespace deluge::model {

namespace params = deluge::modulation::params;

namespace {
/// The UI's decision (`set_stutter_allowed`); no UI mode is up before it first sends one.
bool stutter_allowed_by_ui = true;
} // namespace

void set_stutter_allowed(bool allowed) {
	stutter_allowed_by_ui = allowed;
}

void beginStutter(EffectsOwner owner, ParamManagerForTimeline& paramManager,
                  const std::optional<project::OwnerKey>& key) {
	SongStutter& stutter = currentSong->live.stutter;
	// One stutter at a time, read here rather than from the UI's last decision, so one ended just before (a handover
	// from one owner to the next) lets this begin.
	if (!stutter_allowed_by_ui || stutter.active() || playbackHandler.count_in_active() || stemExport.running()) {
		return;
	}
	const effects::StutterState& settings = owner.effects().stutter.use_song_stutter
	                                            ? currentSong->live.master_channel.binding().effects().stutter
	                                            : owner.effects().stutter;
	UnpatchedParamSet* unpatchedParams = paramManager.getUnpatchedParamSet();
	const int32_t paramValue = deluge::players::shownValue(*unpatchedParams, params::UNPATCHED_STUTTER_RATE);
	const int32_t knobDiffBefore = stutter.lastQuantizedKnobDiff;
	if (settings.quantized) {
		const int32_t basePos = params::knob_pos_for(unpatchedParams->kind, params::UNPATCHED_STUTTER_RATE, paramValue);
		int32_t knobPos = basePos;
		if (knobPos < -39) {
			knobPos = -16; // 4ths
		}
		else if (knobPos < -14) {
			knobPos = -8; // 8ths
		}
		else if (knobPos < 14) {
			knobPos = 0; // 16ths
		}
		else if (knobPos < 39) {
			knobPos = 8; // 32nds
		}
		else {
			knobPos = 16; // 64ths
		}
		// The param stays where it is, so automation playing it back sets the absolute value it recorded: the note
		// length is the snap moved by however far the param has moved from where it began, which is the param plus
		// the snap's offset from it.
		stutter.valueBeforeStuttering = paramValue;
		stutter.lastQuantizedKnobDiff = knobPos - basePos;
	}

	const auto rate = static_cast<uint32_t>(stutterRate(&paramManager, stutter.lastQuantizedKnobDiff,
	                                                    currentSong->getInputTickMagnitude(),
	                                                    playbackHandler.getTimePerInternalTickInverse()));
	if (stutter.begin(*owner.core, settings, rate) != Error::NONE) {
		// No stutter: the snap memory goes back to how it was.
		if (settings.quantized) {
			stutter.lastQuantizedKnobDiff = knobDiffBefore;
		}
		return;
	}
	stutter_ui::began(key);
}

namespace {
/// The stutter's end puts the rate knob back where the gesture expects it: the lane's base (a set no player plays has
/// no transient state, so a base is what it shows), and the player playing the set plays it from now.
void restoreRate(UnpatchedParamSet& unpatchedParams, int32_t value) {
	constexpr int32_t kRate = params::UNPATCHED_STUTTER_RATE;
	unpatchedParams.params[kRate].setBase(*unpatchedParams.docForParam(kRate), unpatchedParams.baselineOf(kRate),
	                                      value);
	deluge::modulation::markLanesChanged(unpatchedParams);
	deluge::players::postPlayed(unpatchedParams, kRate, deluge::players::PlayerCommand::Kind::TEMPORARY, value);
}
} // namespace

void endStutter(ParamManagerForTimeline* paramManager, const std::optional<project::OwnerKey>& key) {
	// A song being read (none is current yet) has no stutter to end.
	if (currentSong != nullptr) {
		SongStutter& stutter = currentSong->live.stutter;
		stutter.end();
		if (paramManager != nullptr) {
			UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
			if (stutter.playing.quantized) {
				// Set back the value it had just before stuttering so orange LEDs are redrawn.
				restoreRate(*unpatchedParams, stutter.valueBeforeStuttering);
			}
			else {
				// Regular Stutter FX (if below middle value, reset it back to middle). Not an Edit: like the quantized
				// restore above, it puts the knob back where the gesture expects it, and records nothing
				if (deluge::players::shownValue(*unpatchedParams, params::UNPATCHED_STUTTER_RATE) < 0) {
					restoreRate(*unpatchedParams, 0);
				}
			}
		}
		stutter.clearSnap();
	}
	stutter_ui::ended(paramManager != nullptr ? key : std::nullopt);
}

void endStutterIfStuttering(const effects::ChainCore& core) {
	if (currentSong != nullptr && currentSong->live.stutter.isStuttering(core)) {
		currentSong->live.stutter.end();
		currentSong->live.stutter.clearSnap();
		stutter_ui::ended(std::nullopt);
	}
}

} // namespace deluge::model
