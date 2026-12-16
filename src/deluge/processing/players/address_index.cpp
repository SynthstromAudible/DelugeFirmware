#include "processing/players/address_index.h"

#include "memory/heaps.h"
#include "model/project_bridge/param_stack.h"
#include "model/topology/topology_generation.h"
#include "modulation/params/param_collection.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include <cstdint>
#include <optional>

namespace deluge::players {

#ifdef DELUGE_HOST
uint32_t addressIndexRenderLookups = 0;
uint32_t addressIndexLookups = 0;
uint32_t addressIndexSplits = 0;
#endif

AddressIndex& AddressIndex::instance() {
	static AddressIndex index;
	return index;
}

void AddressIndex::refresh(::Song& song) {
	const uint32_t setChanges = ParamCollection::anySetChanges();
	const uint32_t topology = model::topology_generation();
	const uint32_t moves = model::owner_generation();
	if (stale_ || song_ != &song || setChanges != set_changes_ || topology != topology_ || moves != owner_moves_) {
		owners_.clear();
		song_ = &song;
		set_changes_ = setChanges;
		topology_ = topology;
		owner_moves_ = moves;
		stale_ = false;
	}
}

const bridge::OwnerLane* AddressIndex::owner(::Song& song, const project::OwnerKey& key) {
#ifdef DELUGE_HOST
	addressIndexLookups++;
#endif
	if (memory::onRenderTier()) {
#ifdef DELUGE_HOST
		addressIndexRenderLookups++;
#endif
		return nullptr; // the index allocates and the interaction tier walks it: the render answers by collection
	}
	refresh(song);
	auto at = owners_.find(key);
	if (at == owners_.end()) {
		// The owner's address with no param: the owner resolves by its key alone
		const project::ParamAddress address{.owner = key.owner, .clip_id = key.clip_id};
		std::optional<bridge::OwnerLane> found = bridge::owner_lane_at(song, address);
		if (!found) {
			return nullptr; // not held: an owner that resolves to none now may appear with nothing announced
		}
		at = owners_.emplace(key, *found).first;
	}
	return &at->second;
}

std::optional<bridge::LaneTarget> AddressIndex::lane(::Song& song, const project::ParamAddress& address) {
	const bridge::OwnerLane* found = owner(song, project::OwnerKey::of(address));
	return found != nullptr ? bridge::lane_in(*found, address) : std::nullopt;
}

ParamCollection* AddressIndex::find(::Song& song, const project::ParamAddress& address) {
	const std::optional<bridge::LaneTarget> found = lane(song, address);
	return found ? found->collection : nullptr;
}

} // namespace deluge::players
