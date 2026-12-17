#include "model/edits/clear_song_automation.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "project/param_address.h"

#include <array>
#include <expected>
#include <optional>
#include <utility>

namespace deluge::edits {

std::expected<Inverse, Error> ClearSongAutomation::apply(Context& ctx) {
	const std::array owners{LaneOwnerSpan{.key = {.owner = project::OwnerId::song(), .clip_id = std::nullopt}}};
	std::optional<RecordedLanes> lanes = clear_lanes(ctx, owners, [](const project::ParamAddress&) { return true; });
	return make_inverse<LaneRecords>(lanes ? std::move(*lanes) : RecordedLanes{});
}

} // namespace deluge::edits
