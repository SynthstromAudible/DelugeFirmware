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

#include "project/baselines.h"
#include "plugin/types/param.h"
#include "project/document.h"
#include "project/lane_write_scope.h"
#include "project/param_holder.h"

#include "project/backed_params.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/record_store.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"

import std.compat;

namespace deluge::project {

int32_t Baselines::param(const OwnerId& owner, plugin::ParamId id) const {
	const DocBaselines* table = of(owner);
	if (table == nullptr) {
		return 0;
	}
	const auto value = table->params.find(id);
	return value == table->params.end() ? 0 : value->second;
}

RouteBaseline Baselines::route(const OwnerId& owner, plugin::ParamId depth) const {
	const DocBaselines* table = of(owner);
	if (table == nullptr) {
		return {};
	}
	const auto route = table->routes.find(depth);
	return route == table->routes.end() ? RouteBaseline{} : route->second;
}

bool Baselines::holds_route(const OwnerId& owner, plugin::ParamId depth) const {
	const DocBaselines* table = of(owner);
	return table != nullptr && table->routes.contains(depth);
}

int32_t Baselines::cc(const OwnerId& owner, uint8_t cc) const {
	const DocBaselines* table = of(owner);
	if (table == nullptr) {
		return 0;
	}
	const auto value = table->ccs.find(cc);
	return value == table->ccs.end() ? 0 : value->second;
}

namespace {

template <param_holder Holder>
std::optional<OwnerId> baseline_owner_in(const Holder& song, const OwnerKey& lane_owner) {
	switch (lane_owner.owner.kind) {
	case OwnerId::Kind::INSTRUMENT:
	case OwnerId::Kind::DRUM:
		return lane_owner.owner;
	case OwnerId::Kind::CLIP:
		// An audio, MIDI or CV clip keeps its lanes itself, over its track's baselines
		if (const std::optional<TrackId> track = song.track_of(ClipId{lane_owner.owner.id})) {
			return OwnerId::instrument(static_cast<uint32_t>(*track));
		}
		return std::nullopt;
	case OwnerId::Kind::SONG:
		return OwnerId::song();
	case OwnerId::Kind::NOTE_ROW:
		return std::nullopt;
	}
	return std::nullopt;
}

} // namespace

std::optional<OwnerId> baseline_owner_of(const Song& song, const OwnerKey& lane_owner) {
	return baseline_owner_in(song, lane_owner);
}

std::optional<OwnerId> baseline_owner_of(const SongDocument& song, const OwnerKey& lane_owner) {
	return baseline_owner_in(song, lane_owner);
}

int32_t baseline_of(const Baselines& baselines, const OwnerId& owner, ParamSpace space, plugin::ParamId id) {
	switch (space) {
	case ParamSpace::ENGINE:
		return (id.value & plugin::kCableDepthFlag) != 0 ? baselines.route(owner, id).amount
		                                                 : baselines.param(owner, id);
	case ParamSpace::MIDI_CC:
		return baselines.cc(owner, static_cast<uint8_t>(id.value));
	case ParamSpace::EXPRESSION:
	case ParamSpace::ARP:
		return 0;
	}
	return 0;
}

int32_t baseline_in(const DocBaselines& table, ParamSpace space, plugin::ParamId id) {
	const auto read = [](const auto& map, const auto& key) -> int32_t {
		const auto found = map.find(key);
		return found != map.end() ? found->second : 0;
	};
	switch (space) {
	case ParamSpace::ENGINE:
		if ((id.value & plugin::kCableDepthFlag) != 0) {
			const auto found = table.routes.find(id);
			return found != table.routes.end() ? found->second.amount : 0;
		}
		return read(table.params, id);
	case ParamSpace::MIDI_CC:
		return read(table.ccs, static_cast<uint8_t>(id.value));
	case ParamSpace::EXPRESSION:
	case ParamSpace::ARP:
		return 0;
	}
	return 0;
}

int32_t baseline_for(const Song& song, const ParamAddress& address) {
	const std::optional<OwnerId> owner = baseline_owner_of(song, OwnerKey::of(address));
	return owner ? baseline_of(song.baselines, *owner, address.space, address.id) : 0;
}

namespace {

/// Where one of an owner's sets is: a backed set's key, or a clip's own set by clip id.
using SetKey = std::variant<BackedParamKey, uint32_t>;

/// What notes a write of store @p S to @p holder: @p by's sink for a song, nothing for a document being built.
template <capture_store S, param_holder Holder>
[[nodiscard]] S::Noted noted_by(const Holder& holder, Recorder by) {
	if constexpr (std::same_as<Holder, Song>) {
		return by.sink<S>(holder);
	}
	else {
		return typename S::Noted{};
	}
}

/// An owner's sets as read: its clipless set first where it has one, then its clips' by id.
struct OwnerSets {
	std::optional<BackedParamKey> clipless;
	std::vector<std::pair<uint32_t, SetKey>> clips;

	/// @brief Visit the clipless set, then each clip's, in that order, each to read.
	template <param_holder Holder, class Visit>
	void read_each(const Holder& song, const Visit& visit) const {
		visit_keys([&](const SetKey& key) {
			const DocParamManager* const set = std::holds_alternative<uint32_t>(key)
			                                       ? song.clip_params.find(std::get<uint32_t>(key))
			                                       : song.backed_params.by_owner.find(std::get<BackedParamKey>(key));
			if (set != nullptr) {
				visit(*set);
			}
		});
	}
	/// @brief As read_each(), each to write: noted first by @p by.
	template <param_holder Holder, class Visit>
	void each(Holder& song, Recorder by, const Visit& visit) const {
		visit_keys([&](const SetKey& key) {
			DocParamManager* const set =
			    std::holds_alternative<uint32_t>(key)
			        ? song.clip_params.writable(std::get<uint32_t>(key), noted_by<ClipParamRecords>(song, by))
			        : song.backed_params.by_owner.writable(std::get<BackedParamKey>(key),
			                                               noted_by<BackedParamRecords>(song, by));
			if (set != nullptr) {
				visit(*set);
			}
		});
	}

private:
	template <class Visit>
	void visit_keys(const Visit& visit) const {
		if (clipless) {
			visit(SetKey{*clipless});
		}
		for (const auto& [id, key] : clips) {
			visit(key);
		}
	}
};

/// @brief Each owner with baselines and its sets.
template <param_holder Holder>
model_map<OwnerId, OwnerSets> owners_of(Holder& song) {
	model_map<OwnerId, OwnerSets> owners;
	for (const auto& [key, sets] : song.backed_params.by_owner) {
		const std::optional<OwnerId> owner = baseline_owner_in(song, {.owner = key.owner, .clip_id = key.clip_id});
		if (!owner) {
			continue;
		}
		if (key.clip_id) {
			owners[*owner].clips.emplace_back(*key.clip_id, SetKey{key});
		}
		else {
			owners[*owner].clipless = key;
		}
	}
	for (const auto& [id, sets] : song.clip_params.by_id) {
		if (const std::optional<OwnerId> owner =
		        baseline_owner_in(song, {.owner = OwnerId::clip(id), .clip_id = std::nullopt})) {
			owners[*owner].clips.emplace_back(id, SetKey{id});
		}
	}
	for (auto& [owner, sets] : owners) {
		std::ranges::sort(sets.clips, {}, &std::pair<uint32_t, SetKey>::first);
	}
	return owners;
}

/// @brief Make @p lane's value an offset from @p baseline; it was one from 0.
void rebase(DocAutoParam& lane, int32_t baseline) {
	lane.clip_offset = add_saturating(lane.clip_offset, -int64_t{baseline});
}

/// @brief Take into @p out the baseline of each param @p set holds a lane of, that @p named (whether the owner has
/// the param) names and @p out has none of yet: its lane's value as read (over baseline 0).
void take_params_from(const DocParamManager& set, DocBaselines& out,
                      const std::predicate<plugin::ParamId> auto& named) {
	for (const std::optional<DocParamSet>& block : set.engine_params) {
		if (!block.has_value()) {
			continue;
		}
		const DocParamSet& params = *block;
		for (std::size_t i = 0; i < params.params.size(); i++) {
			const plugin::ParamId id{params.first.value + static_cast<uint32_t>(i)};
			if (named(id)) {
				out.params.try_emplace(id, base_value(0, params.params[i]));
			}
		}
	}
}

/// @brief Take into @p out each baseline @p set holds that @p out has none of yet: a param's (one @p named names), a
/// route's (its amount and polarity) and a CC's, each its lane's value as read (over baseline 0).
void take_from(const DocParamManager& set, DocBaselines& out, CableDepthOf depth_of,
               const std::predicate<plugin::ParamId> auto& named) {
	take_params_from(set, out, named);
	for (const DocCableDepth& depth : set.cable_depths) {
		// The cable list names a cable by the runtime's word, its depth lanes by the depth id
		const auto cable = std::ranges::find_if(set.cables, [&](const DocCable& entry) {
			return (depth_of != nullptr ? depth_of(entry.depth) : entry.depth) == depth.depth;
		});
		const uint8_t polarity = cable != set.cables.end() ? cable->polarity : RouteBaseline{}.polarity;
		out.routes.try_emplace(depth.depth, RouteBaseline{.amount = base_value(0, depth.amount), .polarity = polarity});
	}
	for (const DocMidiParam& cc : set.midi_params) {
		out.ccs.try_emplace(cc.cc, base_value(0, cc.param));
	}
}

/// @brief One owner's take under the tables its file holds: what they name, and what the take has decided.
struct RouteTake {
	bool routes_named{false};                ///< the owner has a route table
	bool ccs_named{false};                   ///< the owner has a CC table
	CableDepthOf depth_of{nullptr};          ///< how its sets' cable lists name a cable's depth
	std::vector<plugin::ParamId> amounts;    ///< the routes whose amount is decided
	std::vector<plugin::ParamId> polarities; ///< the routes whose polarity is decided (a table's first)
};

/// @brief As take_from(), for an owner whose file names its baselines in part (@p take records its tables): a param as
/// take_from() takes it, a route's amount from @p set where no route table exists, its polarity from @p set where no
/// table names it (each from the first set holding the route), and a CC from @p set where no CC table exists.
void take_named_from(const DocParamManager& set, DocBaselines& out, RouteTake& take,
                     const std::predicate<plugin::ParamId> auto& named) {
	take_params_from(set, out, named);
	for (const DocCableDepth& depth : set.cable_depths) {
		RouteBaseline& route = out.routes[depth.depth];
		if (std::ranges::find(take.amounts, depth.depth) == take.amounts.end()) {
			take.amounts.push_back(depth.depth);
			if (!take.routes_named) {
				route.amount = base_value(0, depth.amount);
			}
		}
		if (std::ranges::find(take.polarities, depth.depth) == take.polarities.end()) {
			take.polarities.push_back(depth.depth);
			// The cable list names a cable by the runtime's word, its depth lanes by the depth id
			const auto cable = std::ranges::find_if(set.cables, [&](const DocCable& entry) {
				return (take.depth_of != nullptr ? take.depth_of(entry.depth) : entry.depth) == depth.depth;
			});
			route.polarity = cable != set.cables.end() ? cable->polarity : RouteBaseline{}.polarity;
		}
	}
	for (const DocMidiParam& cc : set.midi_params) {
		out.ccs.try_emplace(cc.cc, take.ccs_named ? 0 : base_value(0, cc.param));
	}
}

/// @brief Make every lane of @p set, read over baseline 0, an offset from its baseline in @p baselines (a param's
/// slot its owner lacks stays over 0).
void rebase_set(DocParamManager& set, DocBaselines& baselines) {
	for (std::optional<DocParamSet>& block : set.engine_params) {
		if (!block.has_value()) {
			continue;
		}
		DocParamSet& params = *block;
		for (std::size_t i = 0; i < params.params.size(); i++) {
			const auto baseline = baselines.params.find(plugin::ParamId{params.first.value + static_cast<uint32_t>(i)});
			if (baseline != baselines.params.end()) {
				rebase(params.params[i], baseline->second);
			}
		}
	}
	for (DocCableDepth& depth : set.cable_depths) {
		rebase(depth.amount, baselines.routes[depth.depth].amount);
	}
	for (DocMidiParam& cc : set.midi_params) {
		rebase(cc.param, baselines.ccs[cc.cc]);
	}
}

template <param_holder Holder>
void take_baselines_in(Holder& song, const model_map<OwnerId, NamedBaselines>& named, CableDepthOf depth_of,
                       ParamNamed names, Recorder by) {
	const EditGuard guard{ModelEdit::Records};
	for (const auto& [owner, sets] : owners_of(song)) {
		const auto has_param = [&](plugin::ParamId id) {
			if constexpr (std::same_as<Holder, Song>) {
				return names == nullptr || names(song, owner, id);
			}
			else {
				return true; // a decode makes a set's slots from its owner's table
			}
		};
		const RecordWriter<DocBaselines> writer =
		    song.baselines.by_owner.write(owner, noted_by<BaselineRecords>(song, by));
		DocBaselines& baselines = *writer;
		if (const auto tables = named.find(owner); tables != named.end()) {
			// With no route table the first sets' cables make the routes, polarities included (#5425's
			// bindPatchCablePresets): a polarity table alone names none
			const bool routes_named = tables->second.routes;
			if (!routes_named) {
				baselines.routes.clear();
			}
			RouteTake take{.routes_named = routes_named,
			               .ccs_named = tables->second.ccs,
			               .depth_of = depth_of,
			               .amounts = {},
			               .polarities = routes_named ? tables->second.polarities : std::vector<plugin::ParamId>{}};
			sets.read_each(song, [&](const DocParamManager& set) { take_named_from(set, baselines, take, has_param); });
		}
		else {
			sets.read_each(song, [&](const DocParamManager& set) { take_from(set, baselines, depth_of, has_param); });
		}
		sets.each(song, by, [&](DocParamManager& set) { rebase_set(set, baselines); });
	}
}

} // namespace

void take_baselines(Song& song, const model_map<OwnerId, NamedBaselines>& named, CableDepthOf depth_of,
                    ParamNamed names, Recorder by) {
	take_baselines_in(song, named, depth_of, names, by);
}

void take_baselines(SongDocument& song, const model_map<OwnerId, NamedBaselines>& named, CableDepthOf depth_of) {
	take_baselines_in(song, named, depth_of, nullptr, kUnrecorded);
}

namespace {

/// @brief Whether one of @p cables (named through @p depth_of; null: by depth) is the cable of depth id @p depth.
bool holds_route(std::span<const DocCable> cables, plugin::ParamId depth, CableDepthOf depth_of) {
	return std::ranges::any_of(cables, [&](const DocCable& cable) {
		return (depth_of != nullptr ? depth_of(cable.depth) : cable.depth) == depth;
	});
}

} // namespace

std::vector<std::pair<plugin::ParamId, RouteBaseline>> routes_lacking(const Baselines& baselines, const OwnerId& owner,
                                                                      std::span<const DocCable> cables,
                                                                      CableDepthOf depth_of) {
	std::vector<std::pair<plugin::ParamId, RouteBaseline>> lacking;
	const DocBaselines* table = baselines.of(owner);
	if (table == nullptr) {
		return lacking;
	}
	for (const auto& [depth, route] : table->routes) {
		if (route.amount != 0 && !holds_route(cables, depth, depth_of)) {
			lacking.emplace_back(depth, route);
		}
	}
	std::ranges::sort(lacking, {}, [](const auto& route) { return route.first.value; });
	return lacking;
}

bool cables_fit(const Baselines& baselines, const OwnerId& owner, std::span<const DocCable> cables,
                std::span<const plugin::ParamId> new_routes, CableDepthOf depth_of) {
	const auto lacking = routes_lacking(baselines, owner, cables, depth_of);
	std::size_t count = cables.size() + lacking.size();
	bool all_own = !new_routes.empty();
	for (const plugin::ParamId route : new_routes) {
		const bool own = holds_route(cables, route, depth_of);
		all_own = all_own && own;
		count +=
		    own || std::ranges::contains(lacking, route, &std::pair<plugin::ParamId, RouteBaseline>::first) ? 0 : 1;
	}
	// A set loaded over a voice's routes still edits a route that is its own cable: it plays as before
	return count <= kMaxRoutesPerSet || all_own;
}

std::size_t patched_count(const Baselines& baselines, const OwnerId& owner, std::span<const DocCable> cables,
                          CableDepthOf depth_of) {
	return cables.size() + routes_lacking(baselines, owner, cables, depth_of).size();
}

bool routes_fit(const Song& song, const OwnerId& owner, std::span<const plugin::ParamId> new_routes,
                CableDepthOf depth_of) {
	return routes_fit(song, song.baselines, owner, new_routes, depth_of);
}

bool routes_fit(const Song& song, const Baselines& baselines, const OwnerId& owner,
                std::span<const plugin::ParamId> new_routes, CableDepthOf depth_of) {
	return std::ranges::all_of(song.backed_params.by_owner, [&](const auto& entry) {
		const auto& [key, sets] = entry;
		return baseline_owner_of(song, {.owner = key.owner, .clip_id = key.clip_id}) != owner
		       || cables_fit(baselines, owner, sets.cables, new_routes, depth_of);
	});
}

namespace {

template <param_holder Holder>
void pin_lacking_routes_in(Holder& song, CableDepthOf depth_of, CableWordOf word_of, Recorder by) {
	const EditGuard guard{ModelEdit::ParamStore};
	for (auto& [owner, sets] : owners_of(song)) {
		sets.each(song, by, [&](DocParamManager& set) {
			for (const auto& [depth, route] : routes_lacking(song.baselines, owner, set.cables, depth_of)) {
				if (set.cables.size() >= kMaxRoutesPerSet) {
					break; // a full set plays none of the routes it lacks: nothing to pin
				}
				set.cables.push_back(DocCable{.depth = word_of(depth), .polarity = route.polarity});
				if (std::ranges::find(set.cable_depths, depth, &DocCableDepth::depth) == set.cable_depths.end()) {
					set.cable_depths.push_back(DocCableDepth{.depth = depth, .amount = {}});
					set.cable_depths.back().amount.clip_offset = -int64_t{route.amount};
				}
			}
		});
	}
}

template <param_holder Holder>
void take_song_baselines_in(Holder& song, Recorder by) {
	const EditGuard guard{ModelEdit::Records};
	const RecordWriter<DocBaselines> writer =
	    song.baselines.by_owner.write(OwnerId::song(), noted_by<BaselineRecords>(song, by));
	DocBaselines& table = *writer;
	// Back over baseline 0 first, so a second take (a new song's after its defaults) starts from the values
	for (std::optional<DocParamSet>& block : song.master_params.engine_params) {
		if (!block.has_value()) {
			continue;
		}
		DocParamSet& params = *block;
		for (std::size_t i = 0; i < params.params.size(); i++) {
			const auto held = table.params.find(plugin::ParamId{params.first.value + static_cast<uint32_t>(i)});
			if (held != table.params.end()) {
				params.params[i].clip_offset = add_saturating(params.params[i].clip_offset, int64_t{held->second});
			}
		}
	}
	table = {};
	take_from(song.master_params, table, nullptr, [](plugin::ParamId) { return true; });
	rebase_set(song.master_params, table);
}

} // namespace

void pin_lacking_routes(Song& song, CableDepthOf depth_of, CableWordOf word_of, Recorder by) {
	pin_lacking_routes_in(song, depth_of, word_of, by);
}

void pin_lacking_routes(SongDocument& song, CableDepthOf depth_of, CableWordOf word_of) {
	pin_lacking_routes_in(song, depth_of, word_of, kUnrecorded);
}

void take_song_baselines(Song& song, Recorder by) {
	take_song_baselines_in(song, by);
}

void take_song_baselines(SongDocument& song) {
	take_song_baselines_in(song, kUnrecorded);
}

DocParamManager song_param_values(const SongDocument& song) {
	DocParamManager values = song.master_params;
	for (std::optional<DocParamSet>& block : values.engine_params) {
		if (block.has_value()) {
			DocParamSet& params = *block;
			for (std::size_t i = 0; i < params.params.size(); ++i) {
				const plugin::ParamId id{params.first.value + static_cast<uint32_t>(i)};
				DocAutoParam& lane = params.params[i];
				lane.clip_offset = add_saturating(lane.clip_offset, int64_t{song.baselines.param(OwnerId::song(), id)});
			}
		}
	}
	return values;
}

bool reset_offsets(DocParamManager& set, const Baselines& baselines, const std::optional<OwnerId>& owner,
                   CableDepthOf depth_of) {
	bool changed = false;
	const auto zero = [&](DocAutoParam& lane) {
		changed |= lane.clip_offset != 0;
		lane.clip_offset = 0;
	};
	for (std::optional<DocParamSet>& block : set.engine_params) {
		if (block.has_value()) {
			std::ranges::for_each(block->params, zero);
		}
	}
	for (DocCableDepth& depth : set.cable_depths) {
		zero(depth.amount);
	}
	for (DocMidiParam& cc : set.midi_params) {
		zero(cc.param);
	}
	// A cable or CC left unautomated that the owner holds nothing for plays nothing: it leaves the set
	const auto plays_nothing = [&](plugin::ParamId depth) {
		const auto lane = std::ranges::find(set.cable_depths, depth, &DocCableDepth::depth);
		return (lane == set.cable_depths.end() || lane->amount.nodes().empty())
		       && (!owner || baselines.route(*owner, depth).amount == 0);
	};
	const std::size_t cables_before = set.cables.size();
	std::erase_if(set.cables, [&](const DocCable& cable) {
		return plays_nothing(depth_of != nullptr ? depth_of(cable.depth) : cable.depth);
	});
	const std::size_t depths_before = set.cable_depths.size();
	std::erase_if(set.cable_depths, [&](const DocCableDepth& depth) { return plays_nothing(depth.depth); });
	const std::size_t ccs_before = set.midi_params.size();
	std::erase_if(set.midi_params, [&](const DocMidiParam& cc) {
		return cc.param.nodes().empty() && (!owner || baselines.cc(*owner, cc.cc) == 0);
	});
	return changed || set.cables.size() != cables_before || set.cable_depths.size() != depths_before
	       || set.midi_params.size() != ccs_before;
}

void set_baseline(Song& song, const OwnerId& owner, plugin::ParamId id, int32_t value, Recorder by) {
	const EditGuard guard{ModelEdit::Records};
	song.baselines.by_owner.write(owner, by.sink<BaselineRecords>(song))->params[id] = value;
}

void set_route_baseline(Song& song, const OwnerId& owner, plugin::ParamId depth, RouteBaseline route, Recorder by) {
	const EditGuard guard{ModelEdit::Records};
	const RecordWriter<DocBaselines> table = song.baselines.by_owner.write(owner, by.sink<BaselineRecords>(song));
	auto& routes = table->routes;
	// A cleared route keeps a polarity other than the default, which a linked edit recreating it gives it
	if (route.amount == 0 && route.polarity == RouteBaseline{}.polarity) {
		routes.erase(depth);
		return;
	}
	routes[depth] = route;
}

void set_cc_baseline(Song& song, const OwnerId& owner, uint8_t cc, int32_t value, Recorder by) {
	const EditGuard guard{ModelEdit::Records};
	const RecordWriter<DocBaselines> table = song.baselines.by_owner.write(owner, by.sink<BaselineRecords>(song));
	auto& ccs = table->ccs;
	if (value == 0) {
		ccs.erase(cc);
		return;
	}
	ccs[cc] = value;
}

std::vector<OwnerKey> gain_cc(Song& song, const OwnerId& owner, uint8_t cc, Recorder by) {
	const EditGuard guard{ModelEdit::ParamStore};
	std::vector<OwnerKey> gained;
	// Each set is read first, and taken to write only where it gains the CC
	const auto gain = [&](const OwnerKey& set_key, const DocParamManager& read, const auto& write) {
		if (baseline_owner_of(song, set_key) != owner) {
			return;
		}
		if (std::ranges::binary_search(read.midi_params, cc, {}, &DocMidiParam::cc)) {
			return;
		}
		DocParamManager& set = write();
		set.midi_params.insert(std::ranges::lower_bound(set.midi_params, cc, {}, &DocMidiParam::cc),
		                       DocMidiParam{.cc = cc, .param = {}});
		gained.push_back(set_key);
	};
	// A MIDI clip keeps its CCs in its own set, by clip; an instrument's sets are by owner
	std::vector<uint32_t> clips;
	for (const auto& [id, set] : song.clip_params.by_id) {
		clips.push_back(id);
	}
	for (const uint32_t id : clips) {
		gain({.owner = OwnerId::clip(id), .clip_id = std::nullopt}, *song.clip_params.find(id),
		     [&] -> DocParamManager& { return *song.clip_params.writable(id, by.sink<ClipParamRecords>(song)); });
	}
	std::vector<BackedParamKey> backed;
	for (const auto& [key, set] : song.backed_params.by_owner) {
		backed.push_back(key);
	}
	for (const BackedParamKey& key : backed) {
		gain({.owner = key.owner, .clip_id = key.clip_id}, *song.backed_params.by_owner.find(key),
		     [&] -> DocParamManager& {
			     return *song.backed_params.by_owner.writable(key, by.sink<BackedParamRecords>(song));
		     });
	}
	return gained;
}

void shift_offsets(Song& song, const OwnerId& owner, ParamSpace space, plugin::ParamId id, int64_t shift, Recorder by) {
	if (shift == 0) {
		return;
	}
	const EditGuard guard{ModelEdit::ParamStore};
	const model_map<OwnerId, OwnerSets> owners = owners_of(song);
	const auto found = owners.find(owner);
	if (found == owners.end()) {
		return;
	}
	found->second.each(song, by, [&](DocParamManager& set) {
		DocAutoParam* lane = nullptr;
		if (space == ParamSpace::ENGINE) {
			lane = set.findEngineParam(id);
		}
		else if (space == ParamSpace::MIDI_CC) {
			const auto cc =
			    std::ranges::find(set.midi_params, id.value, [](const DocMidiParam& p) { return uint32_t{p.cc}; });
			lane = cc != set.midi_params.end() ? &cc->param : nullptr;
		}
		if (lane != nullptr) {
			lane->clip_offset = add_saturating(lane->clip_offset, shift);
		}
	});
}

std::vector<ClearedCable> clear_route_cables(Song& song, const OwnerId& owner, plugin::ParamId depth,
                                             CableDepthOf depth_of, Recorder by) {
	const EditGuard guard{ModelEdit::ParamStore};
	std::vector<ClearedCable> cleared;
	std::vector<BackedParamKey> keys;
	for (const auto& [key, set] : song.backed_params.by_owner) {
		keys.push_back(key);
	}
	for (const BackedParamKey& key : keys) {
		const OwnerKey set_key{.owner = key.owner, .clip_id = key.clip_id};
		if (baseline_owner_of(song, set_key) != owner) {
			continue;
		}
		const DocParamManager& read = *song.backed_params.by_owner.find(key);
		for (std::size_t c = read.cables.size(); c-- > 0;) {
			const DocParamManager& now = *song.backed_params.by_owner.find(key);
			if ((depth_of != nullptr ? depth_of(now.cables[c].depth) : now.cables[c].depth) != depth) {
				continue;
			}
			const auto held = std::ranges::find(now.cable_depths, depth, &DocCableDepth::depth);
			if (held != now.cable_depths.end() && (held->amount.clip_offset != 0 || !held->amount.nodes().empty())) {
				continue; // it holds a strength of its own: it plays that
			}
			DocParamManager& set = *song.backed_params.by_owner.writable(key, by.sink<BackedParamRecords>(song));
			const auto lane = std::ranges::find(set.cable_depths, depth, &DocCableDepth::depth);
			ClearedCable entry{.set = set_key, .index = c, .cable = set.cables[c], .lane = std::nullopt};
			if (lane != set.cable_depths.end()) {
				entry.lane = *lane;
				set.cable_depths.erase(lane);
			}
			set.cables.erase(set.cables.begin() + static_cast<std::ptrdiff_t>(c));
			cleared.push_back(std::move(entry));
		}
	}
	return cleared;
}

bool cleared_cables_fit(const Song& song, const OwnerId& owner, plugin::ParamId depth, RouteBaseline route,
                        std::span<const ClearedCable> cleared, CableDepthOf depth_of) {
	return cleared_cables_fit(song, song.baselines, owner, depth, route, cleared, depth_of);
}

bool cleared_cables_fit(const Song& song, const Baselines& baselines, const OwnerId& owner, plugin::ParamId depth,
                        RouteBaseline route, std::span<const ClearedCable> cleared, CableDepthOf depth_of) {
	const DefaultWriteScope record_scope{LaneWrite::Fresh}; // a trial copy for a check
	Baselines trial = baselines; // shares every owner's table; only the owner's is copied, by the write
	trial.by_owner.write(owner, kUnrecorded)->routes[depth] = route;
	return std::ranges::all_of(cleared, [&](const ClearedCable& entry) {
		const DocParamManager* set = song.backed_params.find(entry.set.owner, entry.set.clip_id);
		if (set == nullptr) {
			return false;
		}
		std::vector<DocCable> cables = set->cables;
		cables.push_back(entry.cable);
		return cables_fit(trial, owner, cables, {}, depth_of);
	});
}

void restore_route_cables(Song& song, std::span<const ClearedCable> cleared, Recorder by) {
	const EditGuard guard{ModelEdit::ParamStore};
	// The cables went last-index first, set by set: they come back in the opposite order, each at its index
	for (const ClearedCable& entry : std::views::reverse(cleared)) {
		DocParamManager* set =
		    song.backed_params.writable(entry.set.owner, entry.set.clip_id, by.sink<BackedParamRecords>(song));
		if (set == nullptr) {
			continue;
		}
		const std::size_t at = std::min(entry.index, set->cables.size());
		set->cables.insert(set->cables.begin() + static_cast<std::ptrdiff_t>(at), entry.cable);
		if (entry.lane) {
			set->cable_depths.push_back(*entry.lane);
		}
	}
}

void replace_baselines(Song& song, const OwnerId& owner, DocBaselines table, Recorder by) {
	const EditGuard guard{ModelEdit::Records};
	*song.baselines.by_owner.write(owner, by.sink<BaselineRecords>(song)) = std::move(table);
}

} // namespace deluge::project
