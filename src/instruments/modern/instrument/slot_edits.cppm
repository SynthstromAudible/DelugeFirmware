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

module;

#include "effects/slot_state.h"

/// @file
/// @brief The edits a float layer's slot chain takes: a slot added with a fresh id, a slot's kind changed, a slot
/// removed. A kind change and a removal take the cables onto the slot's params with them; a state set by any other
/// route (a preset loaded) keeps its own cables.
export module deluge.instruments.modern.instrument:slot_edits;

import std.compat;
import deluge.instruments.modern.audio.layers;
import deluge.instruments.modern.audio.matrix;
import deluge.instruments.modern.state;

namespace deluge::instruments::modern::instrument {

namespace matrix = instruments::modern::audio::matrix;

} // namespace deluge::instruments::modern::instrument

export namespace deluge::instruments::modern::instrument {

/// @brief Drops from @p layer every cable onto a param of slot @p id, and each depth cable onto one of those cables'
/// depth slots that no cable left uses.
template <class Layer>
void drop_slot_cables(Layer& layer, effects::SlotId id) {
	std::array<bool, matrix::kDepthSlots> freed{};
	std::array<matrix::Cable, matrix::kMaxCables> kept{};
	std::size_t count = 0;
	for (std::size_t c = 0; c < layer.cable_count; ++c) {
		const matrix::Cable& cable = layer.cables[c];
		const bool onto_slot = !cable.to_depth && modern::audio::layers::slot_param(cable.target)
		                       && (cable.target - modern::state::kSlotParam) / modern::state::kSlotParamStride == id;
		if (onto_slot) {
			if (cable.slot < freed.size()) {
				freed[cable.slot] = true;
			}
			continue;
		}
		kept[count++] = cable;
	}
	for (std::size_t c = 0; c < count; ++c) {
		if (!kept[c].to_depth && kept[c].slot < freed.size()) {
			freed[kept[c].slot] = false; // still used
		}
	}
	layer.cable_count = 0;
	for (std::size_t c = 0; c < count; ++c) {
		if (kept[c].to_depth && kept[c].target < freed.size() && freed[kept[c].target]) {
			continue;
		}
		layer.cables[layer.cable_count++] = kept[c];
	}
}

/// @return @p state with slot @p id of layer @p layer of kind @p kind: its state reset and the cables onto its old
/// kind's params gone (its params start at the new kind's defaults when the state is set). Unchanged without the slot.
template <class State>
[[nodiscard]] State with_slot_kind(State state, std::size_t layer, effects::SlotId id, std::string kind) {
	effects::ChainState& chain = state.layers[layer].slots;
	for (std::size_t k = 0; k < std::min<std::size_t>(chain.count, effects::kMaxSlots); ++k) {
		if (chain.slots[k].id == id) {
			chain.slots[k].kind = std::move(kind);
			chain.slots[k].state = serialization::Value::make_map();
			drop_slot_cables(state.layers[layer], id);
			break; // ids are unique
		}
	}
	return state;
}

/// @return @p state without slot @p id of layer @p layer, the cables onto its params gone.
template <class State>
[[nodiscard]] State with_slot_removed(State state, std::size_t layer, effects::SlotId id) {
	effects::ChainState& chain = state.layers[layer].slots;
	std::size_t out = 0;
	for (std::size_t k = 0; k < std::min<std::size_t>(chain.count, effects::kMaxSlots); ++k) {
		if (chain.slots[k].id != id) {
			chain.slots[out++] = std::move(chain.slots[k]);
		}
	}
	for (std::size_t k = out; k < chain.count; ++k) {
		chain.slots[k] = {};
	}
	chain.count = static_cast<uint8_t>(out);
	drop_slot_cables(state.layers[layer], id);
	return state;
}

/// @brief Appends a slot of kind @p kind to layer @p layer of @p state, with the chain's next id (ids are never
/// reused: once 255 is given, next_id is 0 and no slot is added again).
/// @return Its id, or nullopt when the chain is full or its ids are spent.
template <class State>
std::optional<effects::SlotId> add_slot(State& state, std::size_t layer, std::string kind) {
	effects::ChainState& chain = state.layers[layer].slots;
	if (chain.count >= effects::kMaxSlots || chain.next_id == 0) {
		return std::nullopt;
	}
	const effects::SlotId id = chain.next_id;
	chain.slots[chain.count++] = {.id = id, .kind = std::move(kind)};
	chain.next_id = id == 255 ? effects::SlotId{0} : static_cast<effects::SlotId>(id + 1);
	return id;
}

} // namespace deluge::instruments::modern::instrument
