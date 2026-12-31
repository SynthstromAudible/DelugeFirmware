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

#include "model/edits/set_baseline.h"
#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "plugin/types/param.h"
#include "project/baseline_address.h"

#include "model/baselines.h"
#include "model/edits/cable_model.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/song.h"
#include "modulation/params/structure_follow.h"
#include "processing/engines/audio_engine.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/param_address.h"
#include "project/song.h"

import std.compat;

namespace deluge::edits {

namespace {

/// @brief Whether @p at names a cable route: an engine id with the depth flag.
bool is_route(const project::BaselineAddress& at) {
	return at.space == project::ParamSpace::ENGINE && (at.id.value & plugin::kCableDepthFlag) != 0;
}

/// Have each set of @p cables, whose cable came or went, patch as its list now says.
void follow_cables(::Song& song, std::span<const project::ClearedCable> cables) {
	for (const project::ClearedCable& entry : cables) {
		modulation::markStructureChanged(song, entry.set, modulation::StructureKind::Cables,
		                                 edits::cables::records_of(std::span{&entry.cable, 1})[0].target.param_index());
	}
	for (const project::ClearedCable& entry : cables) {
		modulation::followStructureNow(song, entry.set, modulation::StructureKind::Cables);
	}
}

/// @brief The baseline @p owner's lanes play over after an edit of @p at: the engine follows it.
void follow(Context& ctx, const project::BaselineAddress& at) {
	model::follow_baselines(ctx.song, at.owner);
	// The reverb's sidechain copies some of a sound's params and routes: they are read again before the next render
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

} // namespace

Error SetBaseline::apply(Context& ctx) {
	project::Song& model = ctx.model;
	// The step holds the baselines' versions; of the sets it holds a clear's cables (past the shield), while a CC given
	// to a clip lacking it stays after the undo (#5425's)
	const ParamStoresShield sets{model};
	switch (at_.space) {
	case project::ParamSpace::ENGINE:
		if (is_route(at_)) {
			const project::RouteBaseline route = model.baselines.route(at_.owner, at_.id);
			const std::array routes{at_.id};
			if (value_ != 0 && !project::routes_fit(model, at_.owner, routes, bridge::depthOfCableWord)) {
				return Error::TooManyPatchCables;
			}
			project::set_route_baseline(model, at_.owner, at_.id,
			                            {.amount = value_, .polarity = polarity_.value_or(route.polarity)},
			                            deluge::edits::recorder());
			if (value_ == 0 && route.amount != 0) {
				const PastShields<project::ClipParamRecords, project::BackedParamRecords> noted;
				for (const project::ParamAddress& lane :
				     project::lanes_of_baseline(model, at_.owner, at_.space, at_.id)) {
					model.note_lane_as_is(lane, deluge::edits::recorder()); // a cable taken out takes its lane
				}
				const std::vector<project::ClearedCable> cleared = project::clear_route_cables(
				    model, at_.owner, at_.id, bridge::depthOfCableWord, deluge::edits::recorder());
				follow_cables(ctx.song, cleared);
			}
		}
		else {
			project::set_baseline(model, at_.owner, at_.id, value_, deluge::edits::recorder());
		}
		break;
	case project::ParamSpace::MIDI_CC:
		// The CC goes to each clip lacking it, which the undo keeps (#5425's): the step's versions restore the baseline
		model::set_cc_baseline(ctx.song, at_.owner, static_cast<uint8_t>(at_.id.value), value_);
		break;
	case project::ParamSpace::EXPRESSION:
	case project::ParamSpace::ARP:
		return Error::UNSPECIFIED; // no baseline: such a lane plays over 0
	}
	follow(ctx, at_);
	return Error::NONE;
}

} // namespace deluge::edits
