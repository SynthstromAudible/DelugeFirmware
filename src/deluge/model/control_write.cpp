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
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/cables.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/control_layer.h"
#include "model/drum/drum.h"
#include "model/edits/commit.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_baseline.h"
#include "model/edits/set_clip_value.h"
#include "model/edits/set_kit_param_value.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_patch_cable.h"
#include "model/edits/setting_step.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param_behaviour.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"
#include "project/baseline_address.h"
#include "project/baselines.h"
#include "project/lane_view.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/song.h"
#include "project/while_recording.h"
#include "util/notify.h"

import std.compat;
import deluge.base.numeric.int_limits;
import deluge.instruments.classic.patch;

namespace deluge::model {

namespace {

/// What a cable menu's run is of: one cable of one owner's set, in one clip.
struct CableRun {
	project::ParamAddress address;
	[[nodiscard]] bool operator==(const CableRun&) const = default;
};

/// @p value as the int32 lane value the existing edits take.
int32_t narrowed(int64_t value) {
	return static_cast<int32_t>(
	    std::clamp<int64_t>(value, base::numeric::kMinOf<int32_t>, base::numeric::kMaxOf<int32_t>));
}

/// @brief The step a param change takes, as `recordUnautomatedParamChange` opens it: the newest open one of its type
/// joined; while the song records, the pass's own. A control write is an Edit, so its step opens with a menu up (a
/// menu's value turned over the automation view) rather than leaving the write to no step.
edits::StepOpening param_change_step() {
	const ActionType type = actionLogger.getParameterChangeActionType();
	edits::StepOpening opening{.type = type, .addition = ActionAddition::ALLOWED, .from_menu = true};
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
	instruments::classic::patch::CableTarget target{0};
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

/// @brief @p write called with the id of each sound drum of @p kit_output that has a row in @p clip_id, in the kit's
/// order, stopping at the first refusal.
/// @return Error::UNSPECIFIED where the kit or the clip is not found, else the first refusal, else Error::NONE.
template <class Write>
Error for_each_kit_drum(::Song& song, uint32_t kit_output, uint32_t clip_id, Write&& write) {
	::Kit* kit = bridge::kitAt(song, kit_output);
	auto* clip = static_cast<::InstrumentClip*>(song.clipForId(clip_id));
	if (kit == nullptr || clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output != kit) {
		return Error::UNSPECIFIED;
	}
	for (::Drum* drum : kit->drums()) {
		if (drum->type != DrumType::SOUND || !drum->id() || clip->getNoteRowForDrum(drum) == nullptr) {
			continue;
		}
		if (const Error error = write(*drum->id()); error != Error::NONE) {
			return error;
		}
	}
	return Error::NONE;
}

/// @brief Affect Entire under Track Link: each sound drum of @p kit_output with a row in @p clip_id has its own
/// baseline of @p target set to @p value, one undo step for them all, as `SetKitParamValue` writes each drum's clip.
/// @return Error::UNSPECIFIED where the kit or the clip is not found, else the first drum's refusal (the drums before
///         it written), else Error::NONE.
Error write_kit_baselines(::Song& song, uint32_t kit_output, uint32_t clip_id, project::ParamTarget target,
                          int64_t value) {
	return for_each_kit_drum(song, kit_output, clip_id, [&](uint32_t drum) {
		return write_baseline(song, {.owner = project::OwnerId::drum(drum), .space = target.space, .id = target.id},
		                      value);
	});
}

/// The baseline @p write edits in @p context, where it edits one (Track Link).
std::optional<project::BaselineAddress> linked_baseline(::Song& song, const ControlWrite& write,
                                                        const ControlContext& context) {
	if (control_layer(song, write.address, context) != ControlLayer::Baseline) {
		return std::nullopt;
	}
	return project::baseline_address_of(song.project, write.address);
}

/// @brief Make @p value the clip value of @p address in the param-change step: the lane's automation moves with it
/// (#5425's layered editing). What the control turns is made first, as a knob makes it.
/// @return None where the lane is one the model does not hold as a clip value (one a take records, or not in the
///         project tree), which the lane edit writes instead.
std::optional<Error> write_clip_value(::Song& song, const project::ParamAddress& address, int64_t value,
                                      std::optional<instruments::classic::Polarity> polarity) {
	// A route the set lacks is made by the edit itself, so its undo takes it out again
	bool recorded = true;
	if (address.space != project::ParamSpace::ENGINE || !instruments::classic::is_cable_depth(address.id)) {
		project::ParamAddress landed = address;
		const std::optional<bridge::LaneTarget> lane = bridge::lane_for_write(song, landed);
		if (!lane) {
			return Error::UNSPECIFIED;
		}
		if (landed != address || song.project.read_param(address) == nullptr) {
			return std::nullopt;
		}
		// A param whose changes undo never holds (tempo's, say) is written with no step, keeping the history
		recorded = modulation::params::records_unautomated_change(lane->kind, lane->param_id);
	}
	// A turn that leaves the value where it is (a knob at its range's end) writes nothing and opens no step, as a lane
	// edit records no unchanged value
	if (const project::DocAutoParam* lane = song.project.read_param(address);
	    lane != nullptr && project::clip_value(project::baseline_for(song.project, address), *lane) == value) {
		// The reverb's sidechain reads its copies again on any write, as after a lane edit
		if (const std::optional<bridge::LaneTarget> engine = bridge::lane_exact(song, address);
		    engine && edits::copiedByReverbSidechain(*engine)) {
			AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
		}
		return Error::NONE;
	}
	edits::Context ctx{song, song.project};
	edits::SetClipValue edit{address, value, polarity ? std::optional{std::to_underlying(*polarity)} : std::nullopt};
	return recorded ? edits::apply(ctx, edit, param_change_step()) : edits::apply_unheld(ctx, edit);
}

/// The lane edit each source makes outside Track Link, as its path made it before control_write.
Error write_lane(::Song& song, const ControlWrite& write, const ControlContext& context,
                 project::WhileRecording while_recording) {
	using Resolve = edits::SetParamValue::Resolve;
	edits::Context ctx{song, song.project};
	const int32_t value = narrowed(write.value);
	switch (write.source) {
	case ControlSource::CableMenu: {
		edits::SetPatchCable edit{write.address, value,
		                          write.polarity.value_or(instruments::classic::Polarity::Bipolar), while_recording};
		return edits::apply(ctx, edit, edits::setting_step(cable_run(write.address)));
	}
	case ControlSource::Menu: {
		edits::SetParamValue edit{write.address, value, while_recording};
		return edits::apply(ctx, edit);
	}
	case ControlSource::Performance: {
		edits::SetParamValue edit{write.address, value, while_recording, context.region_pos, context.region_length};
		return edits::apply(ctx, edit);
	}
	case ControlSource::Knob:
	case ControlSource::Editor:
	case ControlSource::Learned:
	case ControlSource::Follow: {
		const bool learned = write.source == ControlSource::Learned || write.source == ControlSource::Follow;
		edits::SetParamValue edit{write.address,         value,
		                          while_recording,       context.region_pos,
		                          context.region_length, learned ? Resolve::LEARNED : Resolve::WRITE};
		return edits::apply(ctx, edit);
	}
	}
	return Error::UNSPECIFIED;
}

/// Whether the lane at @p address plays its automation now: automated, the clock running and its clip playing it
/// (#5425's controlFollowsPlayingValue; not a clip held while another plays).
bool follows_automation(::Song& song, const project::ParamAddress& address) {
	if (!playbackHandler.isEitherClockActive()) {
		return false;
	}
	const project::DocAutoParam* lane = song.project.read_param(address);
	if (lane == nullptr || lane->nodes().empty()) {
		return false;
	}
	const std::optional<bridge::LaneTarget> engine = bridge::lane_at(song, address);
	return engine && (engine->timeline == nullptr || engine->timeline->isPlayingAutomationNow());
}

/// @brief The clip value under @p address's curve that plays @p sent now (#5425's setValueFromFollow). Solved from the
/// curve's whole offset at the playhead, not from how far the clamped value playing moved, so a curve pushed past the
/// range keeps what lies past it and the same value sent again changes nothing; a route's is clamped to its strength
/// range. A lane of absolute nodes (tempo's) takes @p sent as it is.
int64_t clip_value_playing(::Song& song, const project::ParamAddress& address, int64_t sent) {
	const project::DocAutoParam* lane = song.project.read_param(address);
	const std::optional<bridge::LaneTarget> engine = bridge::lane_at(song, address);
	if (lane == nullptr || lane->nodes().empty() || lane->absolute_nodes || !engine) {
		return sent;
	}
	const bridge::LaneTiming timing = bridge::lane_timing(*engine);
	const project::LaneView offsets{
	    .nodes = std::span<const project::RelativeParamNode>(lane->nodes().begin(), lane->nodes().end())};
	const int64_t offset = project::wide_value_at_pos(
	    offsets, static_cast<uint32_t>(timing.live_pos),
	    timing.loop_length > 0 ? timing.loop_length : base::numeric::kMaxOf<int32_t>, timing.reversed);
	const int64_t target = sent - offset;
	const bool route = address.space == project::ParamSpace::ENGINE && instruments::classic::is_cable_depth(address.id);
	return route ? project::clamp_to(project::kCableDepthRange, target) : target;
}

} // namespace

uint64_t cable_run(const project::ParamAddress& address) {
	return edits::setting_run(CableRun{address});
}

Error control_write(::Song& song, const ControlWrite& write, const ControlContext& context,
                    project::WhileRecording while_recording) {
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
	if (control_layer(song, write.address, context) == ControlLayer::ClipValue) {
		// A control following what plays moves the curve by its own movement: the value it sends plays now
		const int64_t value = context.follows_playing && follows_automation(song, write.address)
		                          ? clip_value_playing(song, write.address, write.value)
		                          : write.value;
		if (const std::optional<Error> error = write_clip_value(song, write.address, value, write.polarity)) {
			// A gold knob's write marks the instrument edited, as its lane edit does
			if (*error == Error::NONE
			    && (write.source == ControlSource::Knob || write.source == ControlSource::Editor)) {
				edits::mark_owner_edited(song, write.address);
			}
			return *error == Error::TooManyPatchCables ? noticed(*error) : *error;
		}
	}
	// A route the set has no slot for says so, as under Track Link (#5425's displayError of the refusal)
	const Error error = write_lane(song, write, context, while_recording);
	return error == Error::TooManyPatchCables ? noticed(error) : error;
}

Error control_write_kit(::Song& song, uint32_t kit_output, uint32_t clip_id, const ControlWrite& write,
                        const ControlContext& context, project::WhileRecording while_recording) {
	if (linked_baseline(song, write, context)) {
		return noticed(write_kit_baselines(song, kit_output, clip_id, write.address.target(), write.value));
	}
	// Each drum's clip value, its automation moving with it, one step for them all: only where the model holds every
	// drum's lane, so no drum is written twice (its clip value, then the kit's lane edit)
	if (control_layer(song, write.address, context) == ControlLayer::ClipValue) {
		const auto drum_address = [&](uint32_t drum) {
			project::ParamAddress address = write.address;
			address.owner = project::OwnerId::drum(drum);
			address.clip_id = clip_id;
			return address;
		};
		// A route a drum lacks is made by its write
		const bool route = write.address.space == project::ParamSpace::ENGINE
		                   && instruments::classic::is_cable_depth(write.address.id);
		bool held = true;
		(void)for_each_kit_drum(song, kit_output, clip_id, [&](uint32_t drum) {
			held = held && (route || song.project.read_param(drum_address(drum)) != nullptr);
			return Error::NONE;
		});
		if (held) {
			return for_each_kit_drum(song, kit_output, clip_id, [&](uint32_t drum) {
				return write_clip_value(song, drum_address(drum), write.value, std::nullopt).value_or(Error::NONE);
			});
		}
	}
	edits::Context ctx{song, song.project};
	edits::SetKitParamValue edit{kit_output, clip_id, write.address.target(), narrowed(write.value), while_recording};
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
		// A control following what plays reads the value its automation plays now (#5425's getValueForFollow)
		if (context.follows_playing && follows_automation(song, address)) {
			break;
		}
		// The control reads the layer it edits (#5425): the clip value, not what its automation plays now
		if (const project::DocAutoParam* lane = song.project.read_param(address)) {
			const bool route =
			    address.space == project::ParamSpace::ENGINE && instruments::classic::is_cable_depth(address.id);
			return project::clamp_to(route ? project::kCableDepthRange : project::kFullRange,
			                         project::clip_value(project::baseline_for(song.project, address), *lane));
		}
		break;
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
