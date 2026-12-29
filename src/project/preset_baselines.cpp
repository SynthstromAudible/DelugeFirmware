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

#include "project/preset_baselines.h"

#include "plugin/types/param.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/song.h"
#include "project/unrecorded.h"

import std.compat;

namespace deluge::project {

namespace {

/// @brief The depth id of @p cable, as @p depth_of reads a set's list.
plugin::ParamId depth_id(const DocCable& cable, CableDepthOf depth_of) {
	return depth_of != nullptr ? depth_of(cable.depth) : cable.depth;
}

int32_t route_amount(const DocBaselines& table, plugin::ParamId depth) {
	const auto found = table.routes.find(depth);
	return found != table.routes.end() ? found->second.amount : 0;
}

int32_t cc_value(const DocBaselines& table, uint8_t cc) {
	const auto found = table.ccs.find(cc);
	return found != table.ccs.end() ? found->second : 0;
}

int32_t param_value(const DocBaselines& table, plugin::ParamId id) {
	const auto found = table.params.find(id);
	return found != table.params.end() ? found->second : 0;
}

/// @brief Whether @p lane holds nothing of its own: offset 0, no automation.
bool holds_nothing(const DocAutoParam& lane) {
	return lane.clip_offset == 0 && lane.nodes().empty();
}

/// @brief Drop each cable and CC of @p set holding nothing whose route or CC @p before has and @p after clears: it
/// plays nothing.
void drop_cleared(DocParamManager& set, const DocBaselines& before, const DocBaselines& after, CableDepthOf depth_of) {
	const auto cleared_route = [&](plugin::ParamId depth) {
		return route_amount(before, depth) != 0 && route_amount(after, depth) == 0;
	};
	std::erase_if(set.cables, [&](const DocCable& cable) {
		const plugin::ParamId depth = depth_id(cable, depth_of);
		if (!cleared_route(depth)) {
			return false;
		}
		const auto lane = std::ranges::find(set.cable_depths, depth, &DocCableDepth::depth);
		if (lane != set.cable_depths.end() && !holds_nothing(lane->amount)) {
			return false;
		}
		if (lane != set.cable_depths.end()) {
			set.cable_depths.erase(lane);
		}
		return true;
	});
	std::erase_if(set.midi_params, [&](const DocMidiParam& cc) {
		return cc_value(before, cc.cc) != 0 && cc_value(after, cc.cc) == 0 && holds_nothing(cc.param);
	});
}

/// @brief Give @p set an entry at offset 0 of each CC of @p after it lacks (#5425's: a clip lacking a saved CC gains
/// it, so it sends it).
void gain_ccs(DocParamManager& set, const DocBaselines& after) {
	for (const auto& [cc, value] : after.ccs) {
		const auto at = std::ranges::lower_bound(set.midi_params, cc, {}, &DocMidiParam::cc);
		if (at == set.midi_params.end() || at->cc != cc) {
			set.midi_params.insert(at, DocMidiParam{.cc = cc, .param = {}});
		}
	}
}

} // namespace

void keep_values(DocParamManager& set, const DocBaselines& before, const DocBaselines& after) {
	for (std::optional<DocParamSet>& block : set.engine_params) {
		if (!block.has_value()) {
			continue;
		}
		DocParamSet& held = *block;
		for (std::size_t i = 0; i < held.params.size(); i++) {
			const plugin::ParamId id{held.first.value + static_cast<uint32_t>(i)};
			DocAutoParam& lane = held.params[i];
			lane.clip_offset =
			    add_saturating(lane.clip_offset, int64_t{param_value(before, id)} - int64_t{param_value(after, id)});
		}
	}
	for (DocCableDepth& depth : set.cable_depths) {
		depth.amount.clip_offset =
		    add_saturating(depth.amount.clip_offset,
			               int64_t{route_amount(before, depth.depth)} - int64_t{route_amount(after, depth.depth)});
	}
	for (DocMidiParam& cc : set.midi_params) {
		cc.param.clip_offset =
		    add_saturating(cc.param.clip_offset, int64_t{cc_value(before, cc.cc)} - int64_t{cc_value(after, cc.cc)});
	}
}

DocBaselines preset_baselines(const DocBaselines& now, const WrittenValues::Owner& written) {
	DocBaselines after = now;
	for (const auto& [id, value] : written.params) {
		after.params[id] = value;
	}
	after.routes.clear();
	for (const auto& [depth, route] : written.routes) {
		if (route.amount != 0) {
			after.routes[depth] = route;
		}
	}
	after.ccs.clear();
	for (const auto& [cc, value] : written.ccs) {
		if (value != 0) {
			after.ccs[cc] = value;
		}
	}
	return after;
}

std::expected<PresetRebase, RebaseRefusal> prepare_preset_rebase(const Song& song, const WrittenValues& written,
                                                                 std::span<const OwnerKey> kept,
                                                                 CableDepthOf depth_of) {
	PresetRebase rebase;
	for (const auto& [owner, values] : written.owners) {
		OwnerMove move{.owner = owner, .before = {}, .after = {}, .sets = {}};
		if (const DocBaselines* table = song.baselines.of(owner); table != nullptr) {
			move.before = *table;
		}
		move.after = preset_baselines(move.before, values);
		// The new table alone, to count the routes each set lacks under it
		Baselines trial;
		*trial.by_owner.write(owner, kUnrecorded) = move.after;
		bool fits = true;
		const auto prepare = [&](const OwnerKey& key, const DocParamManager& held) {
			if (!fits || baseline_owner_of(song, key) != owner) {
				return;
			}
			DocParamManager set = held;
			if (std::ranges::contains(kept, key)) {
				keep_values(set, move.before, move.after);
			}
			drop_cleared(set, move.before, move.after, depth_of);
			gain_ccs(set, move.after);
			// A set loaded past a voice's routes plays what it can: only a move pushing it further over refuses
			const std::size_t now = patched_count(song.baselines, owner, held.cables, depth_of);
			const std::size_t then = patched_count(trial, owner, set.cables, depth_of);
			fits = then <= kMaxRoutesPerSet || then <= now;
			move.sets.emplace_back(key, std::move(set));
		};
		for (const auto& [key, held] : song.backed_params.by_owner) {
			prepare({.owner = key.owner, .clip_id = key.clip_id}, held);
		}
		// A MIDI or audio clip holds its own set
		for (const auto& [id, held] : song.clip_params.by_id) {
			prepare({.owner = OwnerId::clip(id), .clip_id = std::nullopt}, held);
		}
		if (!fits) {
			return std::unexpected{RebaseRefusal::TooManyRoutes};
		}
		rebase.moves.push_back(std::move(move));
	}
	return rebase;
}

void apply_preset_rebase(Song& song, PresetRebase rebase, Recorder by) {
	const EditGuard guard{ModelEdit::Records};
	for (OwnerMove& move : rebase.moves) {
		for (auto& [key, set] : move.sets) {
			if (key.owner.kind == OwnerId::Kind::CLIP) {
				song.clip_params.put(key.owner.id, std::move(set), by.sink<ClipParamRecords>(song));
			}
			else {
				song.backed_params.put(BackedParamKey{.owner = key.owner, .clip_id = key.clip_id}, std::move(set),
				                       by.sink<BackedParamRecords>(song));
			}
		}
		replace_baselines(song, move.owner, std::move(move.after), by);
	}
}

} // namespace deluge::project
