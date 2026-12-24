#include "model/edits/shift_lane.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_changes.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "project/owner_key.h"
#include "project/param_edit.h"
#include "project/version_capture.h"

import std.compat;

namespace deluge::edits {

std::expected<Inverse, Error> ShiftLane::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lane, not its set
	project::DocAutoParam* lane = lane_at(ctx.song, address_);
	if (lane == nullptr) {
		return std::unexpected(Error::UNSPECIFIED);
	}
	const project::OwnerKey owner = project::OwnerKey::of(address_);
	end_takes(ctx.song, owner);
	note_lane(ctx, address_, *lane);
	const bool moved = project::shift_changed(*lane, amount_, length_);
	mark_lanes_changed(ctx.song, owner);
	if (!moved) {
		return std::unexpected(Error::UNSPECIFIED); // nothing moved: no step
	}
	return Inverse{}; // the lane is all it changes: the step's lane record holds it
}

} // namespace deluge::edits
