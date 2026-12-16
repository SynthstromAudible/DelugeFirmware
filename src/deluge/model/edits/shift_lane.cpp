#include "model/edits/shift_lane.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "project/baselines.h"
#include "project/lane_records.h"
#include "project/owner_key.h"
#include "project/param_edit.h"

#include <cstddef>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

namespace deluge::edits {

std::expected<Inverse, Error> ShiftLane::apply(Context& ctx) {
	if (lanes_) {
		if (!lanes_->run(ctx)) {
			return std::unexpected(Error::BUG); // refusal() turns away a way back whose lane is not as it left it
		}
		return make_inverse<ShiftLane>(address_, std::move(*lanes_));
	}
	project::DocAutoParam* lane = lane_at(ctx.song, address_);
	if (lane == nullptr) {
		return std::unexpected(Error::UNSPECIFIED);
	}
	const project::OwnerKey owner = project::OwnerKey::of(address_);
	end_takes(ctx.song, owner);
	std::optional<project::LaneRecord> record = project::shift_recorded(*lane, amount_, length_);
	mark_lanes_changed(ctx.song, owner);
	if (!record) {
		return std::unexpected(Error::UNSPECIFIED); // nothing moved: no step
	}
	std::vector<LaneEntry> entries;
	entries.push_back({.address = address_, .record = std::move(*record)});
	return make_inverse<ShiftLane>(address_, RecordedLanes{std::move(entries), LaneDirection::Undo});
}

Error ShiftLane::refusal(Context& ctx) const {
	return lanes_ ? lanes_->refusal(ctx) : Error::NONE;
}

void ShiftLane::keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
                            const project::DocBaselines& after) {
	if (lanes_) {
		lanes_->keep_values(set, before, after);
	}
}

std::size_t ShiftLane::memory_bytes() const noexcept {
	return sizeof(*this) + (lanes_ ? lanes_->held_bytes() : 0);
}

bool ShiftLane::absorb(ReversibleEdit& newer) {
	auto& later = static_cast<ShiftLane&>(newer);
	if (!later.lanes_) {
		return true;
	}
	if (lanes_) {
		lanes_->absorb_newer(std::move(*later.lanes_));
	}
	else {
		lanes_ = std::move(later.lanes_);
	}
	return true;
}

} // namespace deluge::edits
