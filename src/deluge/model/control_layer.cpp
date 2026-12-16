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

#include "model/control_layer.h"

#include "model/clip/clip.h"
#include "model/fx/effects_owner.h"
#include "model/lane_owner.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "model/timeline_counter.h"
#include "modulation/params/param.h"
#include "playback/playback_handler.h"
#include "project/param_address.h"
#include "project/track_link.h"

#include <optional>

namespace deluge::model {

namespace {

using project::OwnerId;
using project::ParamAddress;
using project::ParamSpace;

/// @brief The clip whose set @p address names: an audio, MIDI or CV clip's own, or a synth's, kit's or drum's of a
/// clip; none for the song's set or an owner's set of no clip.
::Clip* clip_of(::Song& song, const ParamAddress& address) {
	switch (address.owner.kind) {
	case OwnerId::Kind::CLIP:
		return song.clipForId(address.owner.id);
	case OwnerId::Kind::INSTRUMENT:
	case OwnerId::Kind::DRUM:
		return address.clip_id ? song.clipForId(*address.clip_id) : nullptr;
	case OwnerId::Kind::SONG:
	case OwnerId::Kind::NOTE_ROW:
		return nullptr;
	}
	return nullptr;
}

/// @brief Whether a control's edit on @p timeline records automation now, as #5425's `recordsAutomation` asks: the
/// clock runs past its count-in, recording, and @p timeline (a clip, or the song for its own set) is armed and playing.
bool records_automation(const ::TimelineCounter& timeline) {
	return playbackHandler.isEitherClockActive() && playbackHandler.ticksLeftInCountIn == 0
	       && playbackHandler.recording != RecordingMode::OFF && timeline.armedForRecording
	       && timeline.isPlayingAutomationNow();
}

/// @brief Whether @p address is the stutter rate of an owner whose quantized stutter runs now: its rate is a clip's
/// knob offset then, not a value a baseline holds.
bool quantized_stutter_rate(::Song& song, const ParamAddress& address) {
	const std::optional<bridge::LaneTarget> lane = bridge::lane_at(song, address);
	if (!lane || !modulation::params::isParamStutter(lane->kind, lane->param_id)) {
		return false;
	}
	const std::optional<EffectsOwner> owner = effects_owner_of(lane->owner);
	return owner && song.live.stutter.isStuttering(*owner->core)
	       && modulation::params::isParamQuantizedStutter(lane->kind, lane->param_id, &*owner);
}

} // namespace

ControlLayer control_layer(::Song& song, const ParamAddress& address, const ControlContext& context) {
	if (context.region_length > 0 || context.pad_selected) {
		return ControlLayer::Region;
	}
	::Clip* const clip = clip_of(song, address);
	const ::TimelineCounter* const timeline =
	    clip != nullptr ? static_cast<const ::TimelineCounter*>(clip)
	                    : (address.owner.kind == project::OwnerId::Kind::SONG ? &song : nullptr);
	if (address.space == ParamSpace::EXPRESSION || address.space == ParamSpace::ARP || context.note_lock
	    || context.performance || (timeline != nullptr && records_automation(*timeline))) {
		return ControlLayer::Live;
	}
	if (clip != nullptr && project::track_link(song.project, address.owner) && !quantized_stutter_rate(song, address)) {
		return ControlLayer::Baseline;
	}
	return ControlLayer::ClipValue;
}

} // namespace deluge::model
