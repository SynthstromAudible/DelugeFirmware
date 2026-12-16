#include "model/edits/shift_song_time.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "project/lane_records.h"
#include "project/param_address.h"
#include "project/param_edit.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

namespace deluge::edits {

std::expected<Inverse, Error> ShiftSongTime::apply(Context& ctx) {
	const auto loop_length = static_cast<int32_t>(ctx.song.getLoopLength());
	const std::array owners{
	    LaneOwnerSpan{.key = {.owner = project::OwnerId::song(), .clip_id = std::nullopt}, .length = loop_length}};
	std::vector<LaneEntry> entries =
	    record_lanes(ctx, owners,
	                 [&](const LaneOwnerSpan& /*owner*/, const project::ParamAddress& /*address*/,
	                     project::DocAutoParam& lane) -> std::optional<project::LaneRecord> {
		                 if (lane.nodes().empty() || amount_ == 0) {
			                 return std::nullopt;
		                 }
		                 return amount_ > 0 ? project::insert_time_recorded(lane, from_, amount_)
		                                    : project::delete_time_recorded(lane, from_, -amount_, loop_length);
	                 });
	return make_inverse<LaneRecords>(RecordedLanes{std::move(entries), LaneDirection::Undo});
}

} // namespace deluge::edits
