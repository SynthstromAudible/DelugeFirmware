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

#include "model/project_bridge/param_ids.h"
#include "project/param_automation.h"
#include "project/song.h"

namespace deluge::bridge {

project::DocParamManager* ParamStoreHandle::manager() const {
	if (model == nullptr) {
		return nullptr;
	}
	if (std::holds_alternative<SongMaster>(owner)) {
		return &model->master_params;
	}
	return find_tree_slot(*model, std::get<ParamOwnerKey>(owner));
}

project::DocParamSet* ParamStoreHandle::set(plugin::ParamKind kind) const {
	project::DocParamManager* const found = manager();
	if (found == nullptr) {
		return nullptr;
	}
	std::optional<project::DocParamSet>* const store = storeFor(*found, kind);
	return (store != nullptr && store->has_value()) ? &**store : nullptr;
}

std::vector<project::DocCableDepth>* ParamStoreHandle::cableDepths() const {
	project::DocParamManager* const found = manager();
	return found != nullptr ? &found->cable_depths : nullptr;
}

std::vector<project::DocCable>* ParamStoreHandle::cables() const {
	project::DocParamManager* const found = manager();
	return found != nullptr ? &found->cables : nullptr;
}

std::vector<project::DocMidiParam>* ParamStoreHandle::midiParams() const {
	project::DocParamManager* const found = manager();
	return found != nullptr ? &found->midi_params : nullptr;
}

} // namespace deluge::bridge
