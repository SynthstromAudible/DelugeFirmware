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

#include "model/project_bridge/param_backup.h"
#include "model/project_bridge/controls_bridge.h"

#include "model/clip/clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "util/exceptions.h"

#include <algorithm>
#include <utility>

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

std::optional<project::OwnerId> BackupOwner::adopted() const {
	if (const auto* output = std::get_if<::Output*>(&owner_)) {
		return (*output)->docOutput_ != nullptr && (*output)->id()
		           ? std::optional{project::OwnerId::instrument(*(*output)->id())}
		           : std::nullopt;
	}
	const ::Drum* drum = std::get<::Drum*>(owner_);
	return drum->docDrum_ != nullptr && drum->id() ? std::optional{project::OwnerId::drum(*drum->id())} : std::nullopt;
}

std::optional<project::OwnerId> BackupOwner::any_id() const {
	if (const auto* output = std::get_if<::Output*>(&owner_)) {
		return (*output)->id() ? std::optional{project::OwnerId::instrument(*(*output)->id())} : std::nullopt;
	}
	const ::Drum* drum = std::get<::Drum*>(owner_);
	return drum->id() ? std::optional{project::OwnerId::drum(*drum->id())} : std::nullopt;
}

::Output* BackupOwner::output() const {
	const auto* output = std::get_if<::Output*>(&owner_);
	return output != nullptr ? *output : nullptr;
}

::Drum* BackupOwner::drum() const {
	const auto* drum = std::get_if<::Drum*>(&owner_);
	return drum != nullptr ? *drum : nullptr;
}

ParamManagerForTimeline* cliplessSlotOf(BackupOwner owner) {
	if (::Output* output = owner.output()) {
		return &output->clipless_slot();
	}
	::Drum* drum = owner.drum();
	return drum->type == DrumType::SOUND ? &static_cast<::SoundDrum*>(drum)->clipless_slot() : nullptr;
}

BackupOwner backupOwnerOf(::Sound& sound) {
	if (sound.isDrum()) {
		return BackupOwner{static_cast<::Drum&>(static_cast<::SoundDrum&>(sound))};
	}
	return BackupOwner{static_cast<::Output&>(static_cast<::SoundInstrument&>(sound))};
}

std::list<std::pair<uint32_t, ParamManagerForTimeline>>* ParamBackup::heldOf(BackupOwner owner) {
	if (::Output* output = owner.output()) {
		return &output->held_for_clips_;
	}
	::Drum* drum = owner.drum();
	return drum->type == DrumType::SOUND ? &static_cast<::SoundDrum*>(drum)->held_for_clips_ : nullptr;
}

ParamManager* ParamBackup::getForExactClip(BackupOwner owner, const ::Clip* clip, ParamManager* stealInto) {
	const std::optional<uint32_t> clipId = clipIdOf(clip);
	if (!clipId) {
		ParamManagerForTimeline* clipless = cliplessSlotOf(owner);
		return clipless != nullptr && clipless->containsAnyMainParamCollections() ? takeOrGive(*clipless, stealInto)
		                                                                          : nullptr;
	}
	auto* held = heldOf(owner);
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

ParamManager* ParamBackup::getPreferablyWithClip(BackupOwner owner, const ::Clip* clip, ParamManager* stealInto) {
	// Its set for the clip, else its clipless set, else the first it holds for another clip
	if (clip != nullptr) {
		if (ParamManager* exact = getForExactClip(owner, clip, stealInto)) {
			return exact;
		}
	}
	if (ParamManagerForTimeline* clipless = cliplessSlotOf(owner);
	    clipless != nullptr && clipless->containsAnyMainParamCollections()) {
		return takeOrGive(*clipless, stealInto);
	}
	auto* held = heldOf(owner);
	if (held == nullptr || held->empty()) {
		return nullptr;
	}
	ParamManager* result = takeOrGive(held->front().second, stealInto);
	if (stealInto != nullptr) {
		held->pop_front();
	}
	return result;
}

void ParamBackup::backUp(BackupOwner owner, const ::Clip* clip, ParamManagerForTimeline* paramManager,
                         bool shouldStealExpressionParamsToo) {
	if (!paramManager->containsAnyMainParamCollections()) {
		return;
	}
	const std::optional<uint32_t> clipId = clipIdOf(clip);
	try {
		ParamManager* slot = nullptr;
		if (!clipId) {
			slot = cliplessSlotOf(owner);
		}
		else if (auto* held = heldOf(owner)) {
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
	} catch (deluge::exception&) {
		paramManager->destructAndForgetParamCollections();
	}
}

void ParamBackup::deleteFor(BackupOwner owner) {
	if (ParamManagerForTimeline* clipless = cliplessSlotOf(owner)) {
		clipless->destructAndForgetParamCollections();
	}
	if (auto* held = heldOf(owner)) {
		held->clear();
	}
}

void ParamBackup::forEachHeld(::Song& song,
                              deluge::base::function_ref<void(BackupOwner, uint32_t, ParamManager&)> visit) {
	const auto visitOutput = [&](::Output& output) {
		for (auto& [clip, params] : output.held_for_clips_) {
			visit(BackupOwner{output}, clip, params);
		}
		if (output.type == OutputType::KIT) {
			for (::Drum* drum : static_cast<::Kit&>(output).drums()) {
				if (drum->type == DrumType::SOUND) {
					for (auto& [clip, params] : static_cast<::SoundDrum*>(drum)->held_for_clips_) {
						visit(BackupOwner{*drum}, clip, params);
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

void ParamBackup::clip_gone(::Song& song, uint32_t clipId) {
	std::vector<std::pair<BackupOwner, ParamManager*>> gone;
	forEachHeld(song, [&](BackupOwner owner, uint32_t clip, ParamManager& params) {
		if (clip == clipId) {
			gone.emplace_back(owner, &params);
		}
	});
	for (auto& [owner, params] : gone) {
		if (ParamManagerForTimeline* clipless = cliplessSlotOf(owner)) {
			clipless->destructAndForgetParamCollections();
			clipless->receiveMains(*params);
		}
		auto* held = heldOf(owner);
		std::erase_if(*held, [&](const auto& entry) { return entry.first == clipId; });
	}
}

} // namespace deluge::bridge
