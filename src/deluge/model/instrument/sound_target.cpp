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

#include "model/instrument/sound_target.h"

#include "definitions_cxx.hpp"
#include "instruments/classic/words.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/players/playing_value.h"
#include "processing/ranges_retype.h"
#include "processing/sound/sound.h"
#include "processing/sound/source_resources.h"
#include "project/param_address.h"
#include "project/while_recording.h"
#include "storage/multi_range/multi_range.h"

import std.compat;

namespace params = deluge::modulation::params;

namespace deluge::model {

void retargetRangeAfterRetype(SoundTarget& target, RangesRetype retype) {
	if (!retype.reallocated) {
		return;
	}
	if (retype.cleared) {
		target.rangeIndex = 0;
	}
	if (target.rangeIndex >= 0 && target.rangeIndex < std::ssize(target.source->ranges)) {
		target.range = target.source->ranges.getElement(target.rangeIndex);
	}
}

void setOscTypeFor(SoundTarget& target, deluge::instruments::classic::types::OscType type) {
	const RangesRetypeWatch watch{*target.source};
	deluge::edits::settingFor(
	    *target.sound, deluge::edits::oscSettingPath(target.sourceIndex, "type"),
	    deluge::serialization::Value::make_text(std::string{deluge::instruments::classic::to_string(type)}));
	retargetRangeAfterRetype(target, watch.result());
}

ModelStackWithThreeMainThings* modelStackFor(const SoundTarget& target, void* memory) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	Instrument* instrument = getCurrentInstrument();

	if (!target.clip_screen) {
		return currentSong->setupModelStackWithSongAsTimelineCounter(memory);
	}
	if (instrument->type == OutputType::KIT && clip->affectEntire) {
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(memory);
		return modelStack->addOtherTwoThingsButNoNoteRow(target.mod, target.params);
	}
	NoteRow* noteRow = nullptr;
	if (instrument->type == OutputType::KIT) {
		Drum* selectedDrum = static_cast<Kit*>(instrument)->selected_drum();
		if (selectedDrum) {
			noteRow = clip->getNoteRowForDrum(selectedDrum);
		}
	}
	// The selected drum's row in the clip, or no row
	ModelStackWithNoteRow* withRow =
	    noteRow != nullptr ? deluge::bridge::row_stack_of(memory, *currentSong, *clip, *noteRow) : nullptr;
	if (withRow == nullptr) {
		return currentSong->setupModelStackWithCurrentClip(memory)->addOtherTwoThingsButNoNoteRow(target.mod,
		                                                                                          target.params);
	}
	return withRow->addOtherTwoThings(target.mod, target.params);
}

AudioFileHolder* audioFileHolderFor(const SoundTarget& target) {
	if (getCurrentClip()->type == ClipType::AUDIO) {
		return &getCurrentAudioClip()->sampleHolder;
	}
	return target.range->getAudioFileHolder();
}

void cutSound(const SoundTarget& target) {
	if (getCurrentClip()->type == ClipType::AUDIO) {
		getCurrentAudioClip()->unassignVoiceSample(false);
	}
	else {
		target.sound->killAllVoices();
	}
}

std::optional<deluge::bridge::LaneTarget> patchedLaneFor(const SoundTarget& target, int32_t paramId) {
	if (!target.clip_screen) {
		return std::nullopt;
	}
	InstrumentClip* clip = getCurrentInstrumentClip();
	Instrument* instrument = getCurrentInstrument();
	NoteRow* noteRow = nullptr;
	if (instrument->type == OutputType::KIT && !clip->affectEntire) {
		if (Drum* selectedDrum = static_cast<Kit*>(instrument)->selected_drum()) {
			noteRow = clip->getNoteRowForDrum(selectedDrum);
		}
	}
	const std::optional<deluge::project::ParamAddress> owner =
	    deluge::edits::ownerAddressAt(currentSong, clip, target.mod, noteRow);
	if (!owner) {
		return std::nullopt;
	}
	// A sound's patched param is its engine param of the same number (as setUpSoundParam names it).
	return deluge::bridge::lane_exact(
	    *currentSong,
	    deluge::project::ParamAddress::of(owner->owner, deluge::project::engine_target(static_cast<uint32_t>(paramId)),
		                                  owner->clip_id));
}

void resetSilentOscVolume(const SoundTarget& target) {
	const std::optional<deluge::bridge::LaneTarget> lane =
	    patchedLaneFor(target, params::LOCAL_OSC_A_VOLUME + target.sourceIndex);
	if (!lane || lane->auto_param == nullptr) {
		return;
	}
	// Only the current ParamManager's: another one holding the same sound keeps its own level.
	if (!deluge::players::containsSomething(*lane->collection, lane->param_id, static_cast<uint32_t>(-2147483648))) {
		if (const std::optional<deluge::project::ParamAddress> address = lane->address) {
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::SetParamValue edit{*address,
			                                  2147483647,
			                                  deluge::project::WhileRecording::Record, // a setup write records nothing
			                                  0,
			                                  0,
			                                  deluge::edits::SetParamValue::Resolve::EXACT,
			                                  true,
			                                  deluge::edits::SetParamValue::Write::SETUP};
			deluge::edits::apply(ctx, edit);
		}
	}
}

} // namespace deluge::model
