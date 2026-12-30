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

#include "model/project_bridge/param_tree.h"
#include "model/edits/write_recorder.h"

#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_projection.h"
#include "model/project_bridge/param_store_handle.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/param_address.h"
#include "project/song.h"
#include "project/topology/ids.h"
import std.compat;

namespace deluge::bridge {

namespace params = deluge::modulation::params;

std::optional<ParamOwnerKey> tree_key_for(const ParamOwner& owner, const Clip* clip) {
	const std::optional<uint32_t> clip_id = clip != nullptr ? std::optional{clip->id()} : std::nullopt;
	if (const auto* drum = std::get_if<Drum*>(&owner)) {
		const std::optional<uint32_t> id = (*drum)->id();
		return id ? std::optional<ParamOwnerKey>{project::BackedParamKey{project::OwnerId::drum(*id), clip_id}}
		          : std::nullopt;
	}
	const Output* output = std::get<Output*>(owner);
	if (clip != nullptr
	    && (clip->type == ClipType::AUDIO || output->type == OutputType::MIDI_OUT || output->type == OutputType::CV)) {
		return ParamOwnerKey{project::ClipId{clip->id()}};
	}
	const std::optional<uint32_t> id = output->id();
	return id ? std::optional<ParamOwnerKey>{project::BackedParamKey{project::OwnerId::instrument(*id), clip_id}}
	          : std::nullopt;
}

project::DocParamManager& tree_slot(project::Song& project, const ParamOwnerKey& key) {
	if (const auto* clip = std::get_if<project::ClipId>(&key)) {
		return project.clip_params.write(std::to_underlying(*clip),
		                                 deluge::edits::sink<deluge::project::ClipParamRecords>(project));
	}
	const auto& backed = std::get<project::BackedParamKey>(key);
	return project.backed_params.write(backed.owner, backed.clip_id,
	                                   deluge::edits::sink<deluge::project::BackedParamRecords>(project));
}

project::DocParamManager* find_tree_slot(project::Song& project, const ParamOwnerKey& key) {
	if (const auto* clip = std::get_if<project::ClipId>(&key)) {
		return project.clip_params.writable(std::to_underlying(*clip),
		                                    deluge::edits::sink<deluge::project::ClipParamRecords>(project));
	}
	const auto& backed = std::get<project::BackedParamKey>(key);
	return project.backed_params.writable(backed.owner, backed.clip_id,
	                                      deluge::edits::sink<deluge::project::BackedParamRecords>(project));
}

const project::DocParamManager* read_tree_slot(const project::Song& project, const ParamOwnerKey& key) {
	if (const auto* clip = std::get_if<project::ClipId>(&key)) {
		return project.clip_params.find(std::to_underlying(*clip));
	}
	const auto& backed = std::get<project::BackedParamKey>(key);
	return project.backed_params.find(backed.owner, backed.clip_id);
}

void bind_to_tree(project::Song& project, const ParamOwnerKey& key, ParamManager& manager) {
	// Whatever allocates is done first: the slot itself, an engine set's own store, the copies of the manager's lanes,
	// the cable list's room. The store edit only moves them in and rebinds.
	project::DocParamManager& slot = tree_slot(project, key);
	struct SetCopy {
		ParamSet* set;
		std::optional<project::DocParamSet>* store;
		project::DocParamSet lanes;
	};
	std::vector<SetCopy> sets;
	std::optional<std::vector<project::DocMidiParam>> ccs;
	MIDIParamCollection* midi = nullptr;
	PatchCableSet* cables = nullptr;
	for (ParamCollectionSummary& summary : manager.summaries) {
		ParamCollection* collection = summary.paramCollection;
		if (collection == nullptr) {
			break;
		}
		switch (collection->getParamKind()) {
		case params::Kind::PatchCable:
			cables = static_cast<PatchCableSet*>(collection);
			slot.cables.reserve(kMaxNumPatchCables);
			break;
		case params::Kind::Midi:
			midi = static_cast<MIDIParamCollection*>(collection);
			if (midi->domMidi() != &slot.midi_params) {
				ccs = toDocMidiParams(*midi);
			}
			break;
		default: {
			auto* set = static_cast<ParamSet*>(collection);
			std::optional<project::DocParamSet>* store = storeFor(slot, set->getParamKind());
			if (store == nullptr || (store->has_value() && set->domStore() == &**store)) {
				break;
			}
			set->bindDomStore();
			sets.push_back({set, store, *set->domStore()}); // the manager's lanes replace the slot's
			break;
		}
		}
	}
	const ParamStoreHandle handle{.model = &project, .owner = key};
	const project::EditGuard guard{project::ModelEdit::ParamStore};
	for (SetCopy& copy : sets) {
		*copy.store = std::move(copy.lanes);
		copy.set->bindTreeStore(handle);
	}
	if (ccs) {
		slot.midi_params = std::move(*ccs);
		midi->bindTreeMidi(handle);
		midi->setBaselineOwner(nullptr, {}); // its lanes are a copy over baseline 0, which the rebase below converts
	}
	if (cables != nullptr) {
		cables->relocateDepthsInto(handle);
		cables->bindCables(handle);
	}
	rebase_to_owner(project, key, manager);
}

std::optional<project::OwnerId> baseline_owner_of(const project::Song& project, const ParamOwnerKey& key) {
	if (const auto* clip = std::get_if<project::ClipId>(&key)) {
		return project::baseline_owner_of(project,
		                                  {.owner = project::OwnerId::clip(std::to_underlying(*clip)), .clip_id = {}});
	}
	const auto& backed = std::get<project::BackedParamKey>(key);
	return project::baseline_owner_of(project, {.owner = backed.owner, .clip_id = backed.clip_id});
}

namespace {
/// @brief Call @p visit with each collection of @p manager.
template <class Visit>
void each_collection(ParamManager& manager, Visit&& visit) {
	for (ParamCollectionSummary& summary : manager.summaries) {
		if (summary.paramCollection == nullptr) {
			break;
		}
		visit(*summary.paramCollection);
	}
}
} // namespace

void rebase_to_owner(project::Song& project, const ParamOwnerKey& key, ParamManager& manager) {
	const std::optional<project::OwnerId> owner = baseline_owner_of(project, key);
	each_collection(manager, [&](ParamCollection& collection) {
		collection.rebaseTo(owner ? &project : nullptr, owner.value_or(project::OwnerId{}));
	});
}

void frame_by_owner(project::Song& project, const ParamOwnerKey& key, ParamManager& manager) {
	const std::optional<project::OwnerId> owner = baseline_owner_of(project, key);
	each_collection(manager, [&](ParamCollection& collection) {
		collection.setBaselineOwner(owner ? &project : nullptr, owner.value_or(project::OwnerId{}));
	});
}

namespace {
/// @brief Resolve every collection of @p manager from stores it owns: its owner has no tree key yet, and a binding
/// to another key's slot would outlive that slot.
void unbind_from_tree(ParamManager& manager) {
	for (ParamCollectionSummary& summary : manager.summaries) {
		ParamCollection* collection = summary.paramCollection;
		if (collection == nullptr) {
			break;
		}
		switch (collection->getParamKind()) {
		case params::Kind::PatchCable:
			static_cast<PatchCableSet*>(collection)->ownExternalStores();
			break;
		case params::Kind::Midi: // keyed by its clip, which always has an id
			break;
		default:
			static_cast<ParamSet*>(collection)->ownExternalStore();
			break;
		}
	}
}
} // namespace

void bind_row_to_tree(project::Song& project, Clip& clip, NoteRow& row) {
	if (memory::onRenderTier() || row.drum == nullptr || row.paramManager.summaries[0].paramCollection == nullptr) {
		return;
	}
	if (const std::optional<ParamOwnerKey> key = tree_key_for(row.drum, &clip)) {
		bind_to_tree(project, *key, row.paramManager);
	}
	else {
		unbind_from_tree(row.paramManager);
	}
}

void bind_clip_to_tree(project::Song& project, Clip& clip) {
	// The render binds nothing (it writes no model): a clip it makes is bound when the interaction tier adopts it.
	if (memory::onRenderTier() || clip.output == nullptr) {
		return;
	}
	if (clip.paramManager.summaries[0].paramCollection != nullptr) {
		if (const std::optional<ParamOwnerKey> key = tree_key_for(clip.output, &clip)) {
			bind_to_tree(project, *key, clip.paramManager);
		}
		else {
			unbind_from_tree(clip.paramManager);
		}
	}
	if (clip.type != ClipType::INSTRUMENT) {
		return;
	}
	for (NoteRow& row : static_cast<InstrumentClip&>(clip).noteRows) {
		bind_row_to_tree(project, clip, row);
	}
}

namespace {
/// @brief Bind @p manager to @p key's slots, or to stores it owns when there is no key or the key is @p dying's.
void rebind_away_from(project::Song& project, const std::optional<ParamOwnerKey>& key, const project::OwnerId& dying,
                      ParamManager& manager) {
	const auto* backed = key ? std::get_if<project::BackedParamKey>(&*key) : nullptr;
	if (!key || (backed != nullptr && backed->owner == dying)) {
		unbind_from_tree(manager);
	}
	else {
		bind_to_tree(project, *key, manager);
	}
}
} // namespace

void release_owner_lanes(::Song& song, const project::OwnerId& owner) {
	for (Clip* clip : AllClips::everywhere(&song)) {
		if (clip->output == nullptr) {
			continue;
		}
		if (clip->paramManager.summaries[0].paramCollection != nullptr) {
			rebind_away_from(song.project, tree_key_for(clip->output, clip), owner, clip->paramManager);
		}
		if (clip->type != ClipType::INSTRUMENT) {
			continue;
		}
		for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
			if (row.drum != nullptr && row.paramManager.summaries[0].paramCollection != nullptr) {
				rebind_away_from(song.project, tree_key_for(row.drum, clip), owner, row.paramManager);
			}
		}
	}
	song.project.backed_params.removeOwner(owner,
	                                       deluge::edits::sink<deluge::project::BackedParamRecords>(song.project));
}

bool binds_on_first_touch(ParamCollection& collection) {
	return collection.getParamKind() == params::Kind::Expression;
}

bool bound_to_tree(const ParamManager& manager) {
	for (const ParamCollectionSummary& summary : manager.summaries) {
		ParamCollection* collection = summary.paramCollection; // getParamKind() is not const
		if (collection == nullptr) {
			break;
		}
		// An expression set is made on demand and binds on its first touch (relocateAndResolve).
		if (!collection->domStoreIsExternal() && !binds_on_first_touch(*collection)) {
			return false;
		}
		if (collection->getParamKind() == params::Kind::PatchCable
		    && !static_cast<PatchCableSet*>(collection)->cablesBound()) {
			return false;
		}
	}
	return true;
}

} // namespace deluge::bridge
