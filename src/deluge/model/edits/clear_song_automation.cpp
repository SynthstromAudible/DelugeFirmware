#include "model/edits/clear_song_automation.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_changes.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "project/param_address.h"
#include "project/version_capture.h"

import std;

namespace deluge::edits {

std::expected<Inverse, Error> ClearSongAutomation::apply(Context& ctx) {
	const std::array owners{LaneOwnerSpan{.key = {.owner = project::OwnerId::song(), .clip_id = std::nullopt}}};
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
	(void)clear_lanes(ctx, owners, [](const project::ParamAddress&) { return true; });
	return Inverse{}; // the lanes are all it changes: the step's lane record holds them
}

} // namespace deluge::edits
