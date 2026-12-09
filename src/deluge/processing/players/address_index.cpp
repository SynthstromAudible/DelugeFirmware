#include "processing/players/address_index.h"

#include "memory/heaps.h"
#include "model/topology/topology_generation.h"
#include "modulation/params/param_collection.h"

namespace deluge::players {

#ifdef DELUGE_HOST
uint32_t addressIndexRenderLookups = 0;
uint32_t addressIndexSplits = 0;
#endif

AddressIndex& AddressIndex::instance() {
	static AddressIndex index;
	return index;
}

void AddressIndex::refresh(::Song& song) {
	const uint32_t setChanges = ParamCollection::anySetChanges();
	const uint32_t topology = model::topology_generation();
	if (stale_ || song_ != &song || setChanges != set_changes_ || topology != topology_) {
		owners_.clear();
		song_ = &song;
		set_changes_ = setChanges;
		topology_ = topology;
		stale_ = false;
	}
}

const bridge::OwnerLane* AddressIndex::owner(::Song& song, const project::OwnerKey& key) {
#ifdef DELUGE_HOST
	if (memory::onRenderTier()) {
		addressIndexRenderLookups++;
	}
#endif
	refresh(song);
	auto at = owners_.find(key);
	if (at == owners_.end()) {
		// The owner's address with no param: the owner resolves by its key alone
		const project::ParamAddress address{.owner = key.owner, .clip_id = key.clip_id};
		at = owners_.emplace(key, bridge::owner_lane_at(song, address)).first;
	}
	return at->second ? &*at->second : nullptr;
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
