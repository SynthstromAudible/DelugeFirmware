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

#include "model/preset_rebase.h"
#include "base/error.h"
#include "model/consequence/consequence.h"
#include "model/edits/reversible_edit.h"
#include "model/project_bridge/param_tree.h"
#include "plugin/types/param.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/lane_write_scope.h"

#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/baselines.h"
#include "model/consequence/consequence_edit.h"
#include "model/consequence/consequence_param_change.h"
#include "model/edits/reset_param_values.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/preset_baselines.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "storage/storage_manager.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::save {

namespace {

/// @brief The owner whose baselines @p manager's lanes are offsets from, if it reads any.
std::optional<project::OwnerId> owner_of(const ParamManager& manager) {
	for (const ParamCollectionSummary& summary : manager.summaries) {
		const ParamCollection* collection = summary.paramCollection;
		if (collection == nullptr) {
			break;
		}
		if (collection->baselineTable() != nullptr) {
			return collection->baselineOwner();
		}
	}
	return std::nullopt;
}

/// @brief Where @p out records a preset's values: none for a song's write.
WrittenValues* recording(const Serializer& out) {
	return out.writesLayers() ? nullptr : out.writtenValues();
}

} // namespace

WrittenScope::WrittenScope(Serializer& out, const ParamManager& manager,
                           std::initializer_list<const project::DocParamSet*> blocks)
    : values_{recording(out)} {
	if (values_ == nullptr) {
		return;
	}
	owner_ = values_->owner;
	blocks_ = values_->blocks;
	values_->owner = owner_of(manager);
	values_->blocks.assign(blocks);
	if (values_->owner
	    && !std::ranges::contains(values_->sets, *values_->owner, &decltype(values_->sets)::value_type::first)) {
		values_->sets.emplace_back(*values_->owner, &manager);
	}
}

WrittenScope::~WrittenScope() {
	if (values_ != nullptr) {
		values_->owner = owner_;
		values_->blocks = std::move(blocks_);
	}
}

void record_param(const Serializer& out, const project::DocParamSet& block, plugin::ParamId id, int32_t value) {
	WrittenValues* values = recording(out);
	if (values != nullptr && values->owner && std::ranges::contains(values->blocks, &block)) {
		values->values.param(*values->owner, id, value);
	}
}

void record_route(const Serializer& out, plugin::ParamId depth, project::RouteBaseline route) {
	WrittenValues* values = recording(out);
	if (values != nullptr && values->owner) {
		values->values.route(*values->owner, depth, route);
	}
}

void record_cc(const Serializer& out, uint8_t cc, int32_t value) {
	WrittenValues* values = recording(out);
	if (values != nullptr && values->owner) {
		values->values.cc(*values->owner, cc, value);
	}
}

} // namespace deluge::save

namespace deluge::model {

namespace {

/// @brief The sets of @p song the preset was written from (@p written's), by their keys.
std::vector<project::OwnerKey> kept_sets(::Song& song, const save::WrittenValues& written) {
	std::vector<project::OwnerKey> kept;
	bridge::for_each_tree_manager(song, [&](const bridge::ParamOwnerKey& key, ParamManager& manager) {
		if (!std::ranges::contains(written.sets, &manager, &decltype(written.sets)::value_type::second)) {
			return;
		}
		if (const auto* backed = std::get_if<project::BackedParamKey>(&key)) {
			kept.push_back({.owner = backed->owner, .clip_id = backed->clip_id});
		}
		else if (const auto* clip = std::get_if<project::ClipId>(&key)) {
			kept.push_back({.owner = project::OwnerId::clip(std::to_underlying(*clip)), .clip_id = std::nullopt});
		}
	});
	return kept;
}

/// @brief The set of @p model @p key names: a backed set, or a clip's own.
project::DocParamManager* set_of(project::Song& model, const project::OwnerKey& key) {
	return key.owner.kind == project::OwnerId::Kind::CLIP ? model.clip_params.find(key.owner.id)
	                                                      : model.backed_params.find(key.owner, key.clip_id);
}

/// @brief What an edit's undo or redo record holds of each kept set takes the set's move (a reset's restore holds the
/// set's offsets), and what it holds of each moved owner's baselines the owner's move.
void keep_edit(const project::Song& model, const project::PresetRebase& rebase, std::span<const project::OwnerKey> kept,
               ConsequenceEdit& record) {
	deluge::edits::ReversibleEdit* edit = record.inverse();
	if (edit == nullptr) {
		return;
	}
	for (const project::OwnerKey& key : kept) {
		const std::optional<project::OwnerId> owner = project::baseline_owner_of(model, key);
		const auto move = std::ranges::find(rebase.moves, owner, &project::OwnerMove::owner);
		if (owner && move != rebase.moves.end()) {
			edit->keep_values(key, move->before, move->after);
		}
	}
	// A baseline the record holds moves with its owner's, whichever of the owner's sets the save kept
	for (const project::OwnerMove& move : rebase.moves) {
		edit->keep_baselines(move.owner, move.before, move.after);
	}
}

/// @brief Each undo and redo record of a kept set's lane holds its offset over the baseline it moves from: it takes the
/// same difference as the lane, so undoing it gives back the value it held (#5425's records hold values).
void keep_records(const project::Song& model, const project::PresetRebase& rebase,
                  std::span<const project::OwnerKey> kept) {
	for (Action* first : actionLogger.firstAction) {
		for (Action* action = first; action != nullptr; action = action->nextAction) {
			for (Consequence* c = action->firstConsequence; c != nullptr; c = c->next) {
				if (c->type == Consequence::CONSEQUENCE_EDIT) {
					keep_edit(model, rebase, kept, *static_cast<ConsequenceEdit*>(c));
					continue;
				}
				if (c->type != Consequence::PARAM_CHANGE) {
					continue;
				}
				auto& record = *static_cast<ConsequenceParamChange*>(c);
				const project::OwnerKey key = project::OwnerKey::of(record.address);
				if (!std::ranges::contains(kept, key)) {
					continue;
				}
				const std::optional<project::OwnerId> owner = project::baseline_owner_of(model, key);
				const auto move = std::ranges::find(rebase.moves, owner, &project::OwnerMove::owner);
				if (!owner || move == rebase.moves.end()) {
					continue;
				}
				project::Baselines before;
				*before.by_owner.write(*owner) = move->before;
				project::Baselines after;
				*after.by_owner.write(*owner) = move->after;
				const int64_t shift =
				    int64_t{project::baseline_of(before, *owner, record.address.space, record.address.id)}
				    - int64_t{project::baseline_of(after, *owner, record.address.space, record.address.id)};
				record.state.clip_offset = project::add_saturating(record.state.clip_offset, shift);
			}
		}
	}
}

} // namespace

Error rebase_to_preset(::Song& song, const save::WrittenValues& written) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // a preset save rebases the owners onto what it wrote: no history holds it
	const std::vector<project::OwnerKey> kept = kept_sets(song, written);
	std::expected<project::PresetRebase, project::RebaseRefusal> rebase =
	    project::prepare_preset_rebase(song.project, written.values, kept, bridge::depthOfCableWord);
	if (!rebase) {
		return Error::TooManyPatchCables;
	}
	keep_records(song.project, *rebase, kept);
	// The sets whose lanes change under their offsets, or whose cables or CCs come or go, as they were
	std::vector<std::pair<project::OwnerKey, project::DocParamManager>> changed;
	std::vector<project::OwnerId> owners;
	for (const project::OwnerMove& move : rebase->moves) {
		owners.push_back(move.owner);
		for (const auto& [key, set] : move.sets) {
			const project::DocParamManager* now = set_of(song.project, key);
			if (now != nullptr
			    && (std::ranges::contains(kept, key) || now->cables.size() != set.cables.size()
			        || now->midi_params.size() != set.midi_params.size())) {
				changed.emplace_back(key, *now);
			}
		}
	}
	project::apply_preset_rebase(song.project, std::move(*rebase));
	for (const project::OwnerId& owner : owners) {
		follow_baselines(song, owner);
	}
	for (const auto& [key, before] : changed) {
		edits::follow_param_set(song, key, before);
	}
	return Error::NONE;
}

} // namespace deluge::model
