#pragma once

#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "util/containers.h"

#include <cstddef>
#include <cstdint>
#include <optional>

class ParamCollection;
class Song;

namespace deluge::players {

/// @brief [interaction] The one resolver from a lane's address to its collection, for the interaction tier's hooks by
///        address (shownValue, playingOverride, postPlayed, markLanesChanged). It holds each owner it has found, by
///        its key, and finds a lane in a held owner without finding the owner again; an owner that resolves to none is
///        not held. Every owner is let go of at once when what an owner resolves to may have moved: a set made, moved
///        or gone (ParamCollection::anySetChanges), a clip, output or drum list changed (model::topology_generation),
///        a row's pitch or an output's active clip changed (model::owner_generation), another song, or mark_stale()
///        (an owner adopted its id). It refuses the render (it allocates, and the interaction tier walks it): there
///        every lookup answers none.
class AddressIndex {
public:
	/// @brief The index of the running app.
	[[nodiscard]] static AddressIndex& instance();

	/// @brief Let go of every owner held: the next lookup finds each again.
	void mark_stale() { stale_ = true; }

	/// @brief The lane @p address names in @p song, never made: as bridge::lane_at resolves it, and for an INSTRUMENT
	///        or DRUM owner with no clip the lane of its held params (bridge::owner_lane_at). Use it at once.
	[[nodiscard]] std::optional<bridge::LaneTarget> lane(::Song& song, const project::ParamAddress& address);

	/// @brief The collection holding the lane @p address names in @p song, or nullptr where it names none.
	[[nodiscard]] ParamCollection* find(::Song& song, const project::ParamAddress& address);

	/// @brief The owner @p key names in @p song (its engine stack's parts), or nullptr where it names none.
	[[nodiscard]] const bridge::OwnerLane* owner(::Song& song, const project::OwnerKey& key);

	/// @brief How many owners it holds now.
	[[nodiscard]] std::size_t size() const { return owners_.size(); }

private:
	/// Let go of every owner if any may have moved since they were found.
	void refresh(::Song& song);

	deluge::map<project::OwnerKey, bridge::OwnerLane> owners_;
	const ::Song* song_{nullptr};
	uint32_t set_changes_{0};
	uint32_t topology_{0};
	uint32_t owner_moves_{0};
	bool stale_{true};
};

#ifdef DELUGE_HOST
/// Lookups the render made (host net, RS-ADDRESS-INDEX): the index is the interaction tier's, so none.
extern uint32_t addressIndexRenderLookups;
/// Every lookup, on either tier (host net): a lane in hand needs none, so a test counts them across its calls.
extern uint32_t addressIndexLookups;
/// Lookups by a lane's address that found another collection than the lane's own (host net, the lane overloads of
/// shownValue, playingOverride and postPlayed): an address names one lane, so none.
extern uint32_t addressIndexSplits;
#endif

} // namespace deluge::players
