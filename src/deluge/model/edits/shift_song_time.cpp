#include "model/edits/shift_song_time.h"

#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/song/song.h"
#include "project/param_edit.h"

#include <algorithm>
#include <array>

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

std::expected<Inverse, Error> TrimSongLanes::apply(Context& ctx) {
	const std::array owners{LaneOwnerSpan{.key = {.owner = project::OwnerId::song(), .clip_id = std::nullopt},
	                                      .length = static_cast<int32_t>(ctx.song.getLoopLength())}};
	std::optional<RecordedLanes> lanes = trim_lanes(ctx, owners, static_cast<uint32_t>(std::max(end_, 0)));
	return make_inverse<LaneRecords>(lanes ? std::move(*lanes) : RecordedLanes{});
}

} // namespace deluge::edits
