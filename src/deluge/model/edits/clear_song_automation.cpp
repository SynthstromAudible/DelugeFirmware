#include "model/edits/clear_song_automation.h"

#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"

#include <array>

namespace deluge::edits {

std::expected<Inverse, Error> ClearSongAutomation::apply(Context& ctx) {
	const std::array owners{LaneOwnerSpan{.key = {.owner = project::OwnerId::song(), .clip_id = std::nullopt}}};
	std::optional<RecordedLanes> lanes = clear_lanes(ctx, owners, [](const project::ParamAddress&) { return true; });
	return make_inverse<LaneRecords>(lanes ? std::move(*lanes) : RecordedLanes{});
}

} // namespace deluge::edits
