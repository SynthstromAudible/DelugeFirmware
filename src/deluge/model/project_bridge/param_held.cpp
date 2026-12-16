/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "model/project_bridge/param_held.h"
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "model/project_bridge/controls_bridge.h"

#include "model/clip/clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/audio_output.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/doc_output.h"
#include "project/param_address.h"
#include "storage/flash_storage.h"
#include "util/exceptions.h"

#include <algorithm>
#include <cstdint>
#include <list>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::bridge {

namespace {

std::optional<uint32_t> clipIdOf(const ::Clip* clip) {
	return clip != nullptr ? std::optional{clip->id()} : std::nullopt;
}

/// @brief Move @p from's collections into @p stealInto, or hand @p from back.
ParamManager* takeOrGive(ParamManager& from, ParamManager* stealInto) {
	if (stealInto == nullptr) {
		return &from;
	}
	stealInto->receive(from); // expression params too, if they're here (slightly rare)
	return stealInto;
}

} // namespace

std::optional<project::OwnerId> ParamHolder::adopted() const {
	if (const auto* output = std::get_if<::Output*>(&owner_)) {
		return (*output)->doc() != nullptr && (*output)->id()
		           ? std::optional{project::OwnerId::instrument(*(*output)->id())}
		           : std::nullopt;
	}
	const ::Drum* drum = std::get<::Drum*>(owner_);
	return drum->doc() != nullptr && drum->id() ? std::optional{project::OwnerId::drum(*drum->id())} : std::nullopt;
}

std::optional<project::OwnerId> ParamHolder::any_id() const {
	if (const auto* output = std::get_if<::Output*>(&owner_)) {
		return (*output)->id() ? std::optional{project::OwnerId::instrument(*(*output)->id())} : std::nullopt;
	}
	const ::Drum* drum = std::get<::Drum*>(owner_);
	return drum->id() ? std::optional{project::OwnerId::drum(*drum->id())} : std::nullopt;
}

::Output* ParamHolder::output() const {
	const auto* output = std::get_if<::Output*>(&owner_);
	return output != nullptr ? *output : nullptr;
}

::Drum* ParamHolder::drum() const {
	const auto* drum = std::get_if<::Drum*>(&owner_);
	return drum != nullptr ? *drum : nullptr;
}

namespace {
/// The owner's "its clipless slot holds a view" flag, cleared when the slot is written; nullptr for a drum with no
/// slot.
void clear_view(ParamHolder owner) {
	if (::Output* output = owner.output()) {
		output->clipless_is_view_ = false;
	}
	else if (::Drum* drum = owner.drum(); drum->type == DrumType::SOUND) {
		static_cast<::SoundDrum*>(drum)->clipless_is_view_ = false;
	}
}
} // namespace

namespace {
/// The track's clipless bend-range records, from the set now in its clipless slot (a clip's, at its last clip's
/// going): a range the track recorded, or one the set holds apart from the device's default, is the set's, so a save
/// and the model's read give what plays. A range never set and still the default stays unrecorded, so the file is as
/// before (P5-4a2c3b3).
void recordCliplessBendRanges(ParamHolder owner, ParamManager& slot) {
	::Output* output = owner.output();
	const ExpressionParamSet* expression = slot.getExpressionParamSet();
	if (output == nullptr || output->doc() == nullptr || expression == nullptr) {
		return;
	}
	for (const int32_t which : {BEND_RANGE_MAIN, BEND_RANGE_FINGER_LEVEL}) {
		auto field = which == BEND_RANGE_MAIN ? &project::DocOutput::bend_range : &project::DocOutput::bend_range_mpe;
		const int32_t range = expression->bendRange(which);
		if (output->doc()->*field || range != FlashStorage::defaultBendRange[which]) {
			auto record = output->writeDoc();
			(*record).*field = range;
		}
	}
}
} // namespace

ParamManagerForTimeline* cliplessSlotOf(ParamHolder owner) {
	if (::Output* output = owner.output()) {
		return &output->clipless_slot();
	}
	::Drum* drum = owner.drum();
	return drum->type == DrumType::SOUND ? &static_cast<::SoundDrum*>(drum)->clipless_slot() : nullptr;
}

ParamHolder holderOf(::Sound& sound) {
	if (sound.isDrum()) {
		return ParamHolder{static_cast<::Drum&>(static_cast<::SoundDrum&>(sound))};
	}
	return ParamHolder{static_cast<::Output&>(static_cast<::SoundInstrument&>(sound))};
}

std::list<std::pair<uint32_t, ParamManagerForTimeline>>* held_of(ParamHolder owner) {
	if (::Output* output = owner.output()) {
		return &output->held_for_clips_;
	}
	::Drum* drum = owner.drum();
	return drum->type == DrumType::SOUND ? &static_cast<::SoundDrum*>(drum)->held_for_clips_ : nullptr;
}

ParamManager* held_params_exact(ParamHolder owner, const ::Clip* clip, ParamManager* stealInto) {
	const std::optional<uint32_t> clipId = clipIdOf(clip);
	if (!clipId) {
		ParamManagerForTimeline* clipless = cliplessSlotOf(owner);
		return clipless != nullptr && clipless->containsAnyMainParamCollections() ? takeOrGive(*clipless, stealInto)
		                                                                          : nullptr;
	}
	auto* held = held_of(owner);
	if (held == nullptr) {
		return nullptr;
	}
	auto it = std::ranges::find_if(*held, [&](const auto& entry) { return entry.first == *clipId; });
	if (it == held->end()) {
		return nullptr;
	}
	ParamManager* result = takeOrGive(it->second, stealInto);
	if (stealInto != nullptr) {
		held->erase(it);
	}
	return result;
}

ParamManager* held_params(ParamHolder owner, const ::Clip* clip, ParamManager* stealInto) {
	// Its set for the clip, else its clipless set, else the first it holds for another clip
	if (clip != nullptr) {
		if (ParamManager* exact = held_params_exact(owner, clip, stealInto)) {
			return exact;
		}
	}
	if (ParamManagerForTimeline* clipless = cliplessSlotOf(owner);
	    clipless != nullptr && clipless->containsAnyMainParamCollections()) {
		return takeOrGive(*clipless, stealInto);
	}
	auto* held = held_of(owner);
	if (held == nullptr || held->empty()) {
		return nullptr;
	}
	ParamManager* result = takeOrGive(held->front().second, stealInto);
	if (stealInto != nullptr) {
		held->pop_front();
	}
	return result;
}

void hold_params(ParamHolder owner, const ::Clip* clip, ParamManagerForTimeline* paramManager,
                 bool shouldStealExpressionParamsToo) {
	if (!paramManager->containsAnyMainParamCollections()) {
		return;
	}
	const std::optional<uint32_t> clipId = clipIdOf(clip);
	try {
		ParamManager* slot = nullptr;
		if (!clipId) {
			slot = cliplessSlotOf(owner);
			clear_view(owner); // a set put here is the owner's clipless set, not a view
		}
		else if (auto* held = held_of(owner)) {
			auto it = std::ranges::find_if(*held, [&](const auto& entry) { return entry.first == *clipId; });
			slot = it != held->end() ? &it->second : &held->emplace_back(*clipId, ParamManagerForTimeline{}).second;
		}
		if (slot == nullptr) {
			paramManager->destructAndForgetParamCollections(); // a drum with nowhere to hold them
			return;
		}
		slot->destructAndForgetParamCollections();
		if (shouldStealExpressionParamsToo) {
			slot->receive(*paramManager);
		}
		else {
			slot->receiveMains(*paramManager);
		}
		if (!clipId) {
			recordCliplessBendRanges(owner, *slot);
		}
	} catch (deluge::exception&) {
		paramManager->destructAndForgetParamCollections();
	}
}

void drop_held_params(ParamHolder owner) {
	if (ParamManagerForTimeline* clipless = cliplessSlotOf(owner)) {
		clipless->destructAndForgetParamCollections();
		clear_view(owner);
	}
	if (auto* held = held_of(owner)) {
		held->clear();
	}
}

void for_each_held(::Song& song, deluge::base::function_ref<void(ParamHolder, uint32_t, ParamManager&)> visit) {
	const auto visitOutput = [&](::Output& output) {
		for (auto& [clip, params] : output.held_for_clips_) {
			visit(ParamHolder{output}, clip, params);
		}
		if (output.type == OutputType::KIT) {
			for (::Drum* drum : static_cast<::Kit&>(output).drums()) {
				if (drum->type == DrumType::SOUND) {
					for (auto& [clip, params] : static_cast<::SoundDrum*>(drum)->held_for_clips_) {
						visit(ParamHolder{*drum}, clip, params);
					}
				}
			}
		}
	};
	for (::Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		visitOutput(*output);
	}
	for (::Output* output = song.live.media.first_hibernating_instrument; output != nullptr; output = output->next) {
		visitOutput(*output);
	}
}

void held_clip_gone(::Song& song, uint32_t clipId) {
	std::vector<std::pair<ParamHolder, ParamManager*>> gone;
	for_each_held(song, [&](ParamHolder owner, uint32_t clip, ParamManager& params) {
		if (clip == clipId) {
			gone.emplace_back(owner, &params);
		}
	});
	for (auto& [owner, params] : gone) {
		if (ParamManagerForTimeline* clipless = cliplessSlotOf(owner)) {
			clipless->destructAndForgetParamCollections();
			clipless->receiveMains(*params);
			clear_view(owner);
		}
		auto* held = held_of(owner);
		std::erase_if(*held, [&](const auto& entry) { return entry.first == clipId; });
	}
}

} // namespace deluge::bridge
