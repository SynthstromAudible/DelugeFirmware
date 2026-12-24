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

#include "modulation/params/structure_follow.h"

#include "model/model_log.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/owner_key.h"
#include "project/param_address.h"

import std.compat;

using namespace deluge::log::literals;
using deluge::model::model_log;

namespace deluge::modulation {

namespace {

/// The cables of the sound @p key names in @p song.
std::optional<bridge::SoundCables> cablesOf(::Song& song, const project::OwnerKey& key) {
	return bridge::sound_cables_at(song,
	                               project::ParamAddress{key.owner, project::ParamSpace::ENGINE, {}, key.clip_id});
}

/// The CC collection of the MIDI clip @p key names in @p song.
std::optional<bridge::MidiCcs> ccsOf(::Song& song, const project::OwnerKey& key) {
	return bridge::midi_ccs_at(song, project::ParamAddress{.owner = key.owner, .clip_id = key.clip_id});
}

} // namespace

/// A cable set that followed, and the params to recompute once it is published.
struct FollowedStructure::Followed {
	Sound* sound;
	ParamManager* manager;
	std::bitset<kNumParamsForPatching> params;
};

FollowedStructure::~FollowedStructure() = default;

void PendingStructure::mark(const project::OwnerKey& owner, StructureKind kind) {
	if (const StructureMark marked{owner, kind}; std::ranges::find(marks_, marked) == marks_.end()) {
		marks_.push_back(marked);
	}
}

std::vector<StructureMark> PendingStructure::take() {
	std::vector<StructureMark> marks;
	marks.swap(marks_);
	return marks;
}

void markStructureChanged(::Song& song, const project::OwnerKey& owner, StructureKind kind,
                          std::optional<uint8_t> param) {
	switch (kind) {
	case StructureKind::Cables: {
		// A cable edit names the param its cable reaches, whose patching the follow recomputes: a mark without one
		// would recompute some other param's
		if (!param) {
			model_log::info("cable structure marked with no param: refused"_f);
			return;
		}
		const std::optional<bridge::SoundCables> cables = cablesOf(song, owner);
		if (!cables) {
			return;
		}
		cables->set->markListChanged(*param);
		break;
	}
	case StructureKind::Ccs:
		break;
	}
	song.pendingStructure.mark(owner, kind);
}

void followStructureNow(::Song& song, const project::OwnerKey& owner, StructureKind kind) {
	switch (kind) {
	case StructureKind::Cables: {
		const std::optional<bridge::SoundCables> cables = cablesOf(song, owner);
		if (!cables || !cables->set->listChanged()) {
			return;
		}
		PatchCableSet::recalculateFollowed(*cables->sound, *cables->manager,
		                                   cables->set->followList(*cables->sound, *cables->manager));
		return;
	}
	case StructureKind::Ccs:
		if (const std::optional<bridge::MidiCcs> ccs = ccsOf(song, owner)) {
			ccs->collection->followList();
		}
		return;
	}
}

void FollowedStructure::finish() {
	for (const Followed& done : followed_) {
		PatchCableSet::recalculateFollowed(*done.sound, *done.manager, done.params);
	}
	followed_.clear();
}

FollowedStructure followPendingStructure(::Song& song) {
	FollowedStructure result;
	for (const StructureMark& mark : song.pendingStructure.take()) {
		switch (mark.kind) {
		case StructureKind::Cables: {
			const std::optional<bridge::SoundCables> cables = cablesOf(song, mark.owner);
			if (!cables || !cables->set->listChanged()) {
				continue; // followed already (an undo), or gone
			}
			result.followed_.push_back(
			    {cables->sound, cables->manager, cables->set->followList(*cables->sound, *cables->manager)});
			break;
		}
		case StructureKind::Ccs:
			if (const std::optional<bridge::MidiCcs> ccs = ccsOf(song, mark.owner)) {
				ccs->collection->followList();
			}
			break;
		}
	}
	return result;
}

} // namespace deluge::modulation
