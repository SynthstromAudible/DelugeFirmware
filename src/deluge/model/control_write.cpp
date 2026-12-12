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

#include "model/control_write.h"

#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_baseline.h"
#include "model/edits/set_kit_param_value.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_patch_cable.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/recording_pass.h"
#include "processing/players/playing_value.h"
#include "project/baseline_address.h"
#include "project/baselines.h"
#include "project/song.h"
#include "util/notify.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace deluge::model {

namespace {

/// @p value as the int32 lane value the existing edits take.
int32_t narrowed(int64_t value) {
	return static_cast<int32_t>(
	    std::clamp<int64_t>(value, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
}

/// @brief The step a param change takes, as `recordUnautomatedParamChange` opens it: the newest open one of its type
/// joined; while the song records, the pass's own.
edits::StepOpening param_change_step() {
	const ActionType type = actionLogger.getParameterChangeActionType();
	edits::StepOpening opening{.type = type, .addition = ActionAddition::ALLOWED};
	if (type == ActionType::RECORD) {
		opening.owner = playback::current_pass();
	}
	return opening;
}

/// @brief Make @p value the baseline at @p at, in the param-change step, a run on one baseline kept as its oldest.
Error write_baseline(::Song& song, const project::BaselineAddress& at, int64_t value,
                     std::optional<uint8_t> polarity = {}) {
	edits::Context ctx{song, song.project};
	edits::SetBaseline edit{at, narrowed(value), polarity};
	return edits::apply(ctx, edit, param_change_step());
}

/// @brief The polarity a linked write of @p address gives route @p at: the edited clip's own cable's, else @p offered
/// (a cable menu's), else the baseline's where it has one (none: kept), else its source's default (#5425's).
std::optional<uint8_t> route_polarity(const ::Song& song, const project::ParamAddress& address,
                                      const project::BaselineAddress& at,
                                      std::optional<instruments::classic::Polarity> offered) {
	if (at.space != project::ParamSpace::ENGINE || !instruments::classic::is_cable_depth(at.id)) {
		return std::nullopt;
	}
	const project::Song& model = song.project;
	if (const project::DocParamManager* set = model.backed_params.find(address.owner, address.clip_id)) {
		const auto own = std::ranges::find(
		    set->cables, at.id, [](const project::DocCable& cable) { return bridge::depthOfCableWord(cable.depth); });
		if (own != set->cables.end()) {
			return own->polarity;
		}
	}
	if (offered) {
		return std::to_underlying(*offered);
	}
	// Asked of the project library: the GUI's copy of a map lookup the render shares would be placed in SDRAM
	if (model.baselines.holds_route(at.owner, at.id)) {
		return std::nullopt;
	}
	PatchSource source{};
	synth::CableTarget target{0};
	PatchCableSet::dissectParamId(bridge::cableWordOf(at.id), &target, &source);
	return std::to_underlying(PatchCable::getDefaultPolarity(source));
}

/// @brief @p error, where a linked write was refused, told to the person: a route with no slot in some clip is "too
/// many patch cables", as #5425 shows it.
Error noticed(Error error) {
	if (error != Error::NONE) {
		base::notify::notice(error);
	}
	return error;
}

/// @brief Affect Entire under Track Link: each sound drum of @p kit_output with a row in @p clip_id has its own
/// baseline of @p target set to @p value, one undo step for them all, as `SetKitParamValue` writes each drum's clip.
/// @return Error::UNSPECIFIED where the kit or the clip is not found, else the first drum's refusal (the drums before
///         it written), else Error::NONE.
Error write_kit_baselines(::Song& song, uint32_t kit_output, uint32_t clip_id, project::ParamTarget target,
                          int64_t value) {
	::Kit* kit = bridge::kitAt(song, kit_output);
	auto* clip = static_cast<::InstrumentClip*>(song.clipForId(clip_id));
	if (kit == nullptr || clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output != kit) {
		return Error::UNSPECIFIED;
	}
	for (::Drum* drum : kit->drums()) {
		if (drum->type != DrumType::SOUND || !drum->id() || clip->getNoteRowForDrum(drum) == nullptr) {
			continue;
		}
		if (const Error error = write_baseline(
		        song, {.owner = project::OwnerId::drum(*drum->id()), .space = target.space, .id = target.id}, value);
		    error != Error::NONE) {
			return error;
		}
	}
	return Error::NONE;
}

/// The baseline @p write edits in @p context, where it edits one (Track Link).
std::optional<project::BaselineAddress> linked_baseline(::Song& song, const ControlWrite& write,
                                                        const ControlContext& context) {
	if (control_layer(song, write.address, context) != ControlLayer::Baseline) {
		return std::nullopt;
	}
	return project::baseline_address_of(song.project, write.address);
}

/// The lane edit each source makes outside Track Link, as its path made it before control_write.
Error write_lane(::Song& song, const ControlWrite& write, const ControlContext& context) {
	using Resolve = edits::SetParamValue::Resolve;
	edits::Context ctx{song, song.project};
	const int32_t value = narrowed(write.value);
	switch (write.source) {
	case ControlSource::CableMenu: {
		edits::SetPatchCable edit{write.address, value,
		                          write.polarity.value_or(instruments::classic::Polarity::Bipolar)};
		return edits::apply(ctx, edit);
	}
	case ControlSource::Menu: {
		edits::SetParamValue edit{write.address, value};
		return edits::apply(ctx, edit);
	}
	case ControlSource::Performance: {
		edits::SetParamValue edit{write.address, value, context.region_pos, context.region_length};
		return edits::apply(ctx, edit);
	}
	case ControlSource::Knob:
	case ControlSource::Editor:
	case ControlSource::Learned:
	case ControlSource::Follow: {
		const bool learned = write.source == ControlSource::Learned || write.source == ControlSource::Follow;
		edits::SetParamValue edit{write.address, value, context.region_pos, context.region_length,
		                          learned ? Resolve::LEARNED : Resolve::WRITE};
		return edits::apply(ctx, edit);
	}
	}
	return Error::UNSPECIFIED;
}

} // namespace

Error control_write(::Song& song, const ControlWrite& write, const ControlContext& context) {
	// Under Track Link the control moves its track's baseline, every clip following
	if (const std::optional<project::BaselineAddress> baseline = linked_baseline(song, write, context)) {
		const Error error = noticed(write_baseline(song, *baseline, write.value,
		                                           route_polarity(song, write.address, *baseline, write.polarity)));
		// A gold knob's write marks the instrument edited, as its lane edit does
		if (error == Error::NONE && (write.source == ControlSource::Knob || write.source == ControlSource::Editor)) {
			edits::mark_owner_edited(song, write.address);
		}
		return error;
	}
	return write_lane(song, write, context);
}

Error control_write_kit(::Song& song, uint32_t kit_output, uint32_t clip_id, const ControlWrite& write,
                        const ControlContext& context) {
	if (linked_baseline(song, write, context)) {
		return noticed(write_kit_baselines(song, kit_output, clip_id, write.address.target(), write.value));
	}
	edits::Context ctx{song, song.project};
	edits::SetKitParamValue edit{kit_output, clip_id, write.address.target(), narrowed(write.value)};
	return edits::apply(ctx, edit);
}

std::optional<int32_t> control_value(::Song& song, const project::ParamAddress& address,
                                     const ControlContext& context) {
	switch (control_layer(song, address, context)) {
	case ControlLayer::Baseline:
		if (const std::optional<project::BaselineAddress> at = project::baseline_address_of(song.project, address)) {
			return project::baseline_of(song.project.baselines, at->owner, at->space, at->id);
		}
		break;
	case ControlLayer::Region:
		if (context.pad_selected) {
			const std::optional<bridge::LaneTarget> lane = bridge::lane_at(song, address);
			if (!lane || lane->auto_param == nullptr) {
				return std::nullopt;
			}
			return players::valuePossiblyAtPos(*lane, context.region_pos);
		}
		break;
	case ControlLayer::ClipValue:
	case ControlLayer::Live:
		break;
	}
	// A route the clip lacks reads its baseline through the route it plays (c-i's derived route); one with none reads
	// nothing, which tells a learned knob to make it
	const std::optional<bridge::LaneTarget> lane = bridge::lane_following_take(song, address);
	if (!lane || lane->auto_param == nullptr) {
		return std::nullopt;
	}
	return players::shownValue(*lane); // what plays now: the player's, where one plays the lane
}

} // namespace deluge::model
