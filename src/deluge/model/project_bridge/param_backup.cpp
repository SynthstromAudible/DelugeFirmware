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

ParamManager* ParamBackup::getForExactClip(BackupOwner owner, const ::Clip* clip, ParamManager* stealInto) {
	const std::optional<uint32_t> clipId = clipIdOf(clip);
	if (!clipId) {
		ParamManagerForTimeline* clipless = cliplessSlotOf(owner);
		return clipless != nullptr && clipless->containsAnyMainParamCollections() ? takeOrGive(*clipless, stealInto)
		                                                                          : nullptr;
	}
	if (!owner.adopted()) {
		auto it = std::ranges::find_if(
		    pending, [&](const Pending& entry) { return entry.owner.is(owner) && entry.clip_id == clipId; });
		if (it != pending.end()) {
			ParamManager* result = takeOrGive(it->params, stealInto);
			if (stealInto != nullptr) {
				pending.erase(it);
			}
			return result;
		}
	}
	const std::optional<project::OwnerId> id = owner.adopted() ? owner.adopted() : owner.any_id();
	if (!id) {
		return nullptr;
	}
	auto it = map.find({*id, clipId});
	if (it == map.end()) {
		return nullptr;
	}
	ParamManager* result = takeOrGive(it->second, stealInto);
	if (stealInto != nullptr) {
		map.erase(it);
	}
	return result;
}

ParamManager* ParamBackup::getPreferablyWithClip(BackupOwner owner, const ::Clip* clip, ParamManager* stealInto) {
	// An owner not yet adopted: its pending backup for the clip, else its clipless set, else any pending backup of its.
	// Then (adopted, or nothing pending) its backup for the clip under its id, else its clipless set, else its first.
	const std::optional<uint32_t> clipId = clipIdOf(clip);
	ParamManagerForTimeline* clipless = cliplessSlotOf(owner);
	const bool holdsClipless = clipless != nullptr && clipless->containsAnyMainParamCollections();
	if (!owner.adopted()) {
		auto chosen = pending.end();
		for (auto it = pending.begin(); it != pending.end(); ++it) {
			if (it->owner.is(owner) && clipId && it->clip_id == clipId) {
				chosen = it;
				break;
			}
		}
		if (chosen == pending.end() && holdsClipless) {
			return takeOrGive(*clipless, stealInto);
		}
		if (chosen == pending.end()) {
			chosen = std::ranges::find_if(pending, [&](const Pending& entry) { return entry.owner.is(owner); });
		}
		if (chosen != pending.end()) {
			ParamManager* result = takeOrGive(chosen->params, stealInto);
			if (stealInto != nullptr) {
				pending.erase(chosen);
			}
			return result;
		}
	}
	const std::optional<project::OwnerId> id = owner.adopted() ? owner.adopted() : owner.any_id();
	auto itExact = id && clipId ? map.find({*id, clipId}) : map.end();
	if (itExact == map.end() && holdsClipless) {
		return takeOrGive(*clipless, stealInto);
	}
	if (itExact == map.end() && id) {
		itExact = map.lower_bound({*id, std::nullopt});
		if (itExact != map.end() && itExact->first.owner != *id) {
			itExact = map.end();
		}
	}
	if (itExact == map.end()) {
		return nullptr;
	}
	ParamManager* result = takeOrGive(itExact->second, stealInto);
	if (stealInto != nullptr) {
		map.erase(itExact);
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
		ParamManager* slot = clipId ? nullptr : cliplessSlotOf(owner);
		if (slot != nullptr) {
			// the owner holds its clipless set itself
		}
		else if (const std::optional<project::OwnerId> id = owner.adopted()) {
			slot = &map[project::BackedParamKey{*id, clipId}];
		}
		else {
			auto it = std::ranges::find_if(
			    pending, [&](const Pending& entry) { return entry.owner.is(owner) && entry.clip_id == clipId; });
			slot = it != pending.end() ? &it->params : &pending.emplace_back(Pending{owner, clipId, {}}).params;
		}
		// One that already existed has its contents destroyed and replaced.
		slot->destructAndForgetParamCollections();
		if (shouldStealExpressionParamsToo) {
			slot->receive(*paramManager); // held for an owner not adopted yet, or its clipless set
		}
		else {
			slot->receiveMains(*paramManager);
		}
	} catch (deluge::exception&) {
		// If RAM error, destroy paramManager
		paramManager->destructAndForgetParamCollections();
	}
}

void ParamBackup::deleteFor(BackupOwner owner) {
	if (ParamManagerForTimeline* clipless = cliplessSlotOf(owner)) {
		clipless->destructAndForgetParamCollections();
	}
	if (const std::optional<project::OwnerId> id = owner.any_id()) {
		auto it = map.lower_bound({*id, std::nullopt});
		while (it != map.end() && it->first.owner == *id) {
			it = map.erase(it);
		}
	}
	std::erase_if(pending, [&](const Pending& entry) { return entry.owner.is(owner); });
}

void ParamBackup::clip_gone(::Song& song, uint32_t clipId) {
	const auto make_clipless = [](ParamManagerForTimeline* clipless, ParamManager& from) {
		if (clipless != nullptr) {
			clipless->destructAndForgetParamCollections();
			clipless->receiveMains(from);
		}
	};
	for (auto it = map.begin(); it != map.end();) {
		if (it->first.clip_id != clipId) {
			++it;
			continue;
		}
		const project::OwnerId owner = it->first.owner;
		if (owner.kind == project::OwnerId::Kind::INSTRUMENT) {
			if (::Output* output = outputWithId(song, owner.id)) { // hibernating instruments too
				make_clipless(cliplessSlotOf(output), it->second);
			}
		}
		else if (owner.kind == project::OwnerId::Kind::DRUM) {
			if (::Drum* drum = drumWithId(song, owner.id)) {
				make_clipless(cliplessSlotOf(drum), it->second);
			}
		}
		it = map.erase(it);
	}
	for (auto it = pending.begin(); it != pending.end();) {
		if (it->clip_id != clipId) {
			++it;
			continue;
		}
		make_clipless(cliplessSlotOf(it->owner), it->params);
		it = pending.erase(it);
	}
}

void ParamBackup::adopt(BackupOwner owner) {
	const std::optional<project::OwnerId> id = owner.adopted();
	if (!id) {
		return;
	}
	for (auto it = pending.begin(); it != pending.end();) {
		if (!it->owner.is(owner)) {
			++it;
			continue;
		}
		ParamManager& slot = map[project::BackedParamKey{*id, it->clip_id}];
		slot.destructAndForgetParamCollections();
		slot.receive(it->params);
		it = pending.erase(it);
	}
}

} // namespace deluge::bridge
