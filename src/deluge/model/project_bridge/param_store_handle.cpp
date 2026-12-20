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

#include "model/project_bridge/param_store_handle.h"

#include "memory/heaps.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_tree.h"
#include "modulation/params/lane_publication.h"
#include "plugin/types/param_kind.h"
#include "project/param_automation.h"
#include "project/song.h"
#include "project/topology/ids.h"
import std.compat;

namespace deluge::bridge {

namespace {

/// @return Whether the caller is on the render, which reads published lanes only: a lookup there is a counted fault.
bool render_fault() {
	if (memory::onRenderTier()) {
		modulation::noteRenderModelRead();
		return true;
	}
	return false;
}

} // namespace

const project::DocParamManager* ParamStoreHandle::find() const {
	if (model == nullptr || render_fault()) {
		return nullptr;
	}
	if (std::holds_alternative<SongMaster>(owner)) {
		return &model->master_params;
	}
	const ParamOwnerKey& key = std::get<ParamOwnerKey>(owner);
	const uint32_t stamp = std::holds_alternative<project::ClipId>(key) ? model->clip_params.by_id.stamp()
	                                                                    : model->backed_params.by_owner.stamp();
	if (found.held && found.stamp == stamp) {
		return found.slot;
	}
	const project::DocParamManager* const slot = read_tree_slot(*model, key);
	found = {.slot = slot, .stamp = stamp, .held = true};
	return slot;
}

project::DocParamManager* ParamStoreHandle::write() const {
	if (model == nullptr || render_fault()) {
		return nullptr;
	}
	if (std::holds_alternative<SongMaster>(owner)) {
		return &model->master_params;
	}
	// Looked up each time: a version an undo step or a copy of the store shares is copied before it is written
	return find_tree_slot(*model, std::get<ParamOwnerKey>(owner));
}

const project::DocParamSet* ParamStoreHandle::set(plugin::ParamKind kind) const {
	const project::DocParamManager* const manager = find();
	if (manager == nullptr) {
		return nullptr;
	}
	const std::optional<project::DocParamSet>* const store = storeFor(*manager, kind);
	return (store != nullptr && store->has_value()) ? &**store : nullptr;
}

const std::vector<project::DocCableDepth>* ParamStoreHandle::cableDepths() const {
	const project::DocParamManager* const manager = find();
	return manager != nullptr ? &manager->cable_depths : nullptr;
}

const std::vector<project::DocCable>* ParamStoreHandle::cables() const {
	const project::DocParamManager* const manager = find();
	return manager != nullptr ? &manager->cables : nullptr;
}

const std::vector<project::DocMidiParam>* ParamStoreHandle::midiParams() const {
	const project::DocParamManager* const manager = find();
	return manager != nullptr ? &manager->midi_params : nullptr;
}

project::DocParamSet* ParamStoreHandle::write_set(plugin::ParamKind kind) const {
	// Read first: a set the manager does not hold is not written for
	if (set(kind) == nullptr) {
		return nullptr;
	}
	project::DocParamManager* const manager = write();
	std::optional<project::DocParamSet>* const store = storeFor(*manager, kind);
	return &**store;
}

project::DocParamSet* ParamStoreHandle::make_set(plugin::ParamKind kind, std::size_t params) const {
	if (model == nullptr || render_fault()) {
		return nullptr;
	}
	project::DocParamManager& manager = std::holds_alternative<SongMaster>(owner)
	                                        ? model->master_params
	                                        : tree_slot(*model, std::get<ParamOwnerKey>(owner));
	std::optional<project::DocParamSet>* const store = storeFor(manager, kind);
	if (store == nullptr) {
		return nullptr;
	}
	if (!store->has_value()) {
		project::DocParamSet made;
		made.first = firstParamId(kind);
		made.params.resize(params);
		*store = std::move(made);
	}
	return &**store;
}

std::vector<project::DocCableDepth>* ParamStoreHandle::write_cable_depths() const {
	project::DocParamManager* const manager = write();
	return manager != nullptr ? &manager->cable_depths : nullptr;
}

std::vector<project::DocCable>* ParamStoreHandle::write_cables() const {
	project::DocParamManager* const manager = write();
	return manager != nullptr ? &manager->cables : nullptr;
}

std::vector<project::DocMidiParam>* ParamStoreHandle::write_midi_params() const {
	project::DocParamManager* const manager = write();
	return manager != nullptr ? &manager->midi_params : nullptr;
}

} // namespace deluge::bridge
