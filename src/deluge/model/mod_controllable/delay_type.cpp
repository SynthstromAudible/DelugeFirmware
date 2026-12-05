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

#include "model/mod_controllable/delay_type.h"

#include "libdeluge/system.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/change_effect.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/delay_arena_app.h"
#include "model/note/note_row.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_backup.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "util/functions.h"
#include "util/structural_edit_probe.h"

#include <algorithm>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace params = deluge::modulation::params;

namespace deluge::model {
namespace {

/// The value a feedback knob at its minimum holds.
constexpr int32_t kFeedbackMinimum = std::numeric_limits<int32_t>::min();

/// @return Whether param @p id of @p set is above its minimum or automated, reading @p before in its place when it
/// is the changed one.
bool paramLifted(ParamSet& set, int32_t id, const ParamBefore& before) {
	AutoParam& param = set.params[id];
	if (&param == before.param) {
		return before.value != kFeedbackMinimum || before.automated;
	}
	if (param.getCurrentValue() != kFeedbackMinimum) {
		return true;
	}
	const deluge::project::DocAutoParam* doc = set.docForParam(id);
	return doc != nullptr && param.isAutomated(*doc);
}

/// @return Whether a patch cable of @p cables reaches the delay's feedback, directly or through another cable's depth;
/// the changed cable named by @p before counts only if its amount was not 0.
bool cableReachesFeedback(PatchCableSet& cables, const ParamBefore& before) {
	for (int32_t c = 0; c < cables.numPatchCables; c++) {
		const PatchCable& cable = cables.patchCables[c];
		if (cable.destination.param_index() != params::GLOBAL_DELAY_FEEDBACK) {
			continue;
		}
		if (&cable.param == before.param && before.value == 0) {
			continue;
		}
		return true;
	}
	return false;
}

} // namespace

bool delayCouldSound(ParamManager& paramManager, bool sound, const ParamBefore& before) {
	if (!paramManager.containsAnyMainParamCollections()) {
		return false;
	}
	if (!sound) {
		return paramLifted(*paramManager.getUnpatchedParamSet(), params::UNPATCHED_DELAY_AMOUNT, before);
	}
	return paramLifted(*paramManager.getPatchedParamSet(), params::GLOBAL_DELAY_FEEDBACK, before)
	       || cableReachesFeedback(*paramManager.getPatchCableSet(), before);
}

void forEachChain(Song& song, const std::function<void(EffectsOwner, ParamManager&)>& visit) {
	for (InstrumentClip* clip : InstrumentClips::everywhere(&song)) {
		Output* output = clip->output;
		if (output == nullptr) {
			continue;
		}
		if (output->type == OutputType::SYNTH) {
			visit(*static_cast<SoundInstrument*>(output)->effectsOwner(), clip->paramManager);
		}
		else if (output->type == OutputType::KIT) {
			visit(*static_cast<Kit*>(output)->effectsOwner(), clip->paramManager);
			for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
				NoteRow& row = clip->noteRows[i];
				if (row.drum != nullptr && row.drum->type == DrumType::SOUND) {
					visit(*static_cast<SoundDrum*>(row.drum)->effectsOwner(), row.paramManager);
				}
			}
		}
	}
	for (AudioClip* clip : AudioClips::everywhere(&song)) {
		if (clip->output != nullptr) {
			visit(*static_cast<AudioOutput*>(clip->output)->effectsOwner(), clip->paramManager);
		}
	}
	visit(song.live.master_channel.asEffectsOwner(), song.paramManager);
	// An output with an effects chain (a synth, a kit or an audio track) as that owner; null for MIDI and CV.
	const auto audioOwnerOf = [](Output* output) -> std::optional<EffectsOwner> {
		const bool hasChain =
		    output->type == OutputType::SYNTH || output->type == OutputType::KIT || output->type == OutputType::AUDIO;
		return hasChain ? deluge::model::effects_owner_of(deluge::model::owner_of(*output)) : std::nullopt;
	};
	// A backup's owner by its address, or (not yet adopted) itself.
	const auto engineOf = [&](deluge::project::OwnerId owner) -> std::optional<EffectsOwner> {
		if (owner.kind == deluge::project::OwnerId::Kind::DRUM) {
			Drum* drum = deluge::bridge::drumWithId(song, owner.id);
			return drum != nullptr && drum->type == DrumType::SOUND ? static_cast<SoundDrum*>(drum)->effectsOwner()
			                                                        : std::nullopt;
		}
		Output* output = deluge::bridge::outputWithId(song, owner.id); // hibernating instruments too
		return output != nullptr ? audioOwnerOf(output) : std::nullopt;
	};
	for (auto& [key, paramManager] : song.live.param_backup.map) {
		if (const std::optional<EffectsOwner> owner = engineOf(key.owner)) {
			visit(*owner, paramManager);
		}
	}
	// Each track's clipless set, and each sound drum's, held by the owner (hibernating instruments too)
	const auto clipless_of = [&](Output& output) {
		if (ParamManagerForTimeline* clipless = output.clipless_params()) {
			if (const std::optional<EffectsOwner> owner = audioOwnerOf(&output)) {
				visit(*owner, *clipless);
			}
		}
		if (output.type == OutputType::KIT) {
			for (Drum* drum : static_cast<Kit&>(output).drums()) {
				if (drum->type == DrumType::SOUND) {
					if (ParamManagerForTimeline* clipless = static_cast<SoundDrum*>(drum)->clipless_params()) {
						visit(*static_cast<SoundDrum*>(drum)->effectsOwner(), *clipless);
					}
				}
			}
		}
	};
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		clipless_of(*output);
	}
	for (Output* output = song.live.media.first_hibernating_instrument; output != nullptr; output = output->next) {
		clipless_of(*output);
	}
	for (deluge::bridge::ParamBackup::Pending& entry : song.live.param_backup.pending) {
		if (Output* output = entry.owner.output()) {
			if (const std::optional<EffectsOwner> owner = audioOwnerOf(output)) {
				visit(*owner, entry.params);
			}
		}
		else if (Drum* drum = entry.owner.drum(); drum->type == DrumType::SOUND) {
			visit(*static_cast<SoundDrum*>(drum)->effectsOwner(), entry.params);
		}
	}
}

namespace {

/// @brief Gives @p owner its type, when its file saved none, from whether any of its param managers could sound.
void resolve(Song& song, EffectsOwner owner, bool couldSound) {
	bool& pending = owner.binding->delay_type_pending;
	if (!pending) {
		return;
	}
	pending = false;
	const deluge::effects::DelayType type = owner.effects().delay.type;
	deluge::effects::DelayType resolved = type;
	if (!couldSound) {
		resolved = deluge::effects::DelayType::OFF;
	}
	else if (type == deluge::effects::DelayType::OFF) {
		resolved = deluge::effects::DelayType::DIGITAL;
	}
	if (resolved != type) {
		// Through the owner's slot or chain where it has one, so the model's record holds the type too.
		deluge::serialization::Value value =
		    deluge::serialization::Value::makeScalar(std::string(deluge::effects::to_string(resolved)));
		// In the song being settled, which a load has not made current yet: each owner plays its record already.
		deluge::edits::changeEffect(song, owner, "delay/type", std::move(value));
	}
}

/// @brief Resolves each pending owner of @p song that @p wanted accepts, from all of its param managers.
void resolveWhere(Song& song, const std::function<bool(const EffectsOwner&)>& wanted) {
	std::vector<std::pair<EffectsOwner, bool>> owners;
	forEachChain(song, [&](EffectsOwner owner, ParamManager& paramManager) {
		if (!owner.binding->delay_type_pending || !wanted(owner)) {
			return;
		}
		const bool could = delayCouldSound(paramManager, owner.sound != nullptr);
		auto found = std::ranges::find_if(owners, [&](const auto& entry) { return entry.first.core == owner.core; });
		if (found == owners.end()) {
			owners.emplace_back(owner, could);
		}
		else {
			found->second = found->second || could;
		}
	});
	for (const auto& [owner, could] : owners) {
		resolve(song, owner, could);
	}
}

} // namespace

DelayParamRole delayParamRole(const deluge::bridge::LaneTarget& lane) {
	if (deluge::model::is_none(lane.owner)) {
		return DelayParamRole::NONE;
	}
	const bool rate = (lane.kind == params::Kind::PATCHED && lane.param_id == params::GLOBAL_DELAY_RATE)
	                  || (lane.kind == params::Kind::UNPATCHED_GLOBAL && lane.param_id == params::UNPATCHED_DELAY_RATE);
	if (rate) {
		return DelayParamRole::RATE;
	}
	bool reaches = false;
	switch (lane.kind) {
	case params::Kind::PATCHED:
		reaches = lane.param_id == params::GLOBAL_DELAY_FEEDBACK;
		break;
	case params::Kind::UNPATCHED_GLOBAL:
		reaches = lane.param_id == params::UNPATCHED_DELAY_AMOUNT;
		break;
	case params::Kind::PATCH_CABLE: {
		deluge::synth::CableTarget destination;
		PatchSource source{};
		PatchCableSet::dissectParamId(lane.param_id, &destination, &source);
		reaches = destination.param_index() == params::GLOBAL_DELAY_FEEDBACK;
		break;
	}
	default:
		break;
	}
	return (reaches && lane.manager != nullptr) ? DelayParamRole::FEEDBACK : DelayParamRole::NONE;
}

void onDelayParamModified(const deluge::bridge::LaneTarget& lane, int32_t oldValue, bool automatedBefore) {
	const DelayParamRole role = delayParamRole(lane);
	if (role == DelayParamRole::NONE) {
		return;
	}
	const EffectsOwner effects = *deluge::model::effects_owner_of(lane.owner);
	if (role == DelayParamRole::RATE) {
		if (currentSong != nullptr && effects.effects().delay.type != deluge::effects::DelayType::OFF) {
			refreshDelayReserve(*currentSong, effects);
		}
		return;
	}
	if (effects.effects().delay.type != deluge::effects::DelayType::OFF) {
		return;
	}
	ParamManager& paramManager = *lane.manager;
	const bool sound = effects.sound != nullptr;
	if (!delayCouldSound(paramManager, sound)
	    || delayCouldSound(paramManager, sound,
	                       {.param = lane.auto_param, .value = oldValue, .automated = automatedBefore})) {
		return;
	}
	// The Edit a press of the feedback knob makes: the press cycle's step from OFF. It is applied here, inside the
	// change that lifted the feedback (itself an Edit when it is the knob's), as an undo step of its own; it reads and
	// writes only the owner's delay type, so the outer Edit, still applying, is not disturbed by it.
	deluge::edits::changeEffect(effects, "delay/type",
	                            deluge::serialization::Value::makeScalar(std::string(deluge::effects::to_string(
	                                deluge::effects::next_delay_type(deluge::effects::DelayType::OFF)))));
}

namespace {

/// @return The tick inverse @p song's synced delays play at: the external clock's when it drives playback, otherwise
/// @p song's own tempo (a song being loaded is not yet the current one).
uint32_t tickInverseFor(Song& song) {
	return playbackHandler.isExternalClockActive() ? playbackHandler.getTimePerInternalTickInverse(true)
	                                               : song.project.transport.inverse_samples_per_timer_tick;
}

/// @return The tape, in frames, a delay whose rate param lives in @p paramManager needs with @p settings.
std::size_t reserveIn(ParamManager& paramManager, bool sound, const deluge::effects::DelayState& settings,
                      uint32_t timePerInternalTickInverse) {
	if (!paramManager.containsAnyMainParamCollections()) {
		return 0;
	}
	// The render's rate with no cable or modulation on it.
	const int32_t value = sound ? paramManager.getPatchedParamSet()->getValue(params::GLOBAL_DELAY_RATE)
	                            : paramManager.getUnpatchedParamSet()->getValue(params::UNPATCHED_DELAY_RATE);
	const int32_t userRate = deluge::effects::final_value(deluge::effects::Delay::kRate, value);
	const int32_t rate = deluge::effects::synced_delay_rate(userRate, settings, timePerInternalTickInverse);
	return deluge::effects::tape_shape(static_cast<uint32_t>(rate), true).frames;
}

/// @brief Sets each of @p reserves' owners its reserve inside one section, then maintains the arena.
void applyReserves(std::span<const std::pair<EffectsOwner, std::size_t>> reserves) {
	{
		AudioExcludedSection section; // the render reads the arena's slots
		for (const auto& [owner, frames] : reserves) {
			owner.core->delay().setReserve(frames);
		}
		deluge::noteStructuralEdit(deluge::StructuralContainer::DELAY_TAPE);
	}
	maintainDelayArena();
}

} // namespace

std::size_t delayReserveFrames(Song& song, const deluge::effects::ChainCore& core,
                               const deluge::effects::DelayState& settings, bool sound) {
	if (settings.type == deluge::effects::DelayType::OFF) {
		return 0;
	}
	const uint32_t inverse = tickInverseFor(song);
	std::size_t frames = 0;
	forEachChain(song, [&](EffectsOwner candidate, ParamManager& paramManager) {
		if (candidate.core == &core) {
			frames = std::max(frames, reserveIn(paramManager, sound, settings, inverse));
		}
	});
	return frames;
}

void refreshDelayReserve(Song& song, EffectsOwner owner) {
	const std::pair<EffectsOwner, std::size_t> reserve{
	    owner, delayReserveFrames(song, *owner.core, owner.effects().delay, owner.sound != nullptr)};
	applyReserves({&reserve, 1});
}

void refreshDelayReserves(Song& song) {
	const uint32_t inverse = tickInverseFor(song);
	std::vector<std::pair<EffectsOwner, std::size_t>> reserves;
	forEachChain(song, [&](EffectsOwner owner, ParamManager& paramManager) {
		const deluge::effects::DelayState& settings = owner.effects().delay;
		if (settings.type == deluge::effects::DelayType::OFF) {
			return;
		}
		const std::size_t frames = reserveIn(paramManager, owner.sound != nullptr, settings, inverse);
		auto found = std::ranges::find_if(reserves, [&](const auto& entry) { return entry.first.core == owner.core; });
		if (found == reserves.end()) {
			reserves.emplace_back(owner, frames);
		}
		else {
			found->second = std::max(found->second, frames);
		}
	});
	if (!reserves.empty()) {
		applyReserves(reserves);
	}
}

void settleLoadedDelays(Song& song) {
	resolvePendingDelayTypes(song);
	refreshDelayReserves(song);
}

void resolvePendingDelayTypes(Song& song) {
	resolveWhere(song, [](const EffectsOwner&) { return true; });
}

} // namespace deluge::model
