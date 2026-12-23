#include "model/edits/shift_song_time.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "project/param_address.h"
#include "project/param_edit.h"
#include "project/version_capture.h"

import std.compat;

namespace deluge::edits {

std::expected<Inverse, Error> ShiftSongTime::apply(Context& ctx) {
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lanes, not their sets
	const auto loop_length = static_cast<int32_t>(ctx.song.getLoopLength());
	const std::array owners{
	    LaneOwnerSpan{.key = {.owner = project::OwnerId::song(), .clip_id = std::nullopt}, .length = loop_length}};
	(void)change_lanes(
	    ctx, owners,
	    [&](const LaneOwnerSpan& /*owner*/, const project::ParamAddress& address, project::DocAutoParam& lane) {
		    if (lane.nodes().empty() || amount_ == 0) {
			    return false;
		    }
		    note_lane(ctx, address, lane);
		    return amount_ > 0 ? project::insert_time_changed(lane, from_, amount_)
			                   : project::delete_time_changed(lane, from_, -amount_, loop_length);
	    });
	return Inverse{}; // the lanes are all it changes: the step's lane record holds them
}

} // namespace deluge::edits
