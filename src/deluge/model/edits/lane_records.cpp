#include "model/edits/lane_records.h"

#include "model/project_bridge/lane_target.h"
#include "model/song/song.h"
#include "modulation/automation/lane_ops.h"
#include "project/baselines.h"
#include "project/owner_key.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace deluge::edits {

namespace {

/// Whether an entry before @p at in @p entries names the same lane: only a lane's first entry meets the lane as it
/// stands, each later one the state the earlier left.
bool seen_before(const std::vector<LaneEntry>& entries, std::vector<LaneEntry>::const_iterator at) {
	return std::any_of(entries.begin(), at, [&](const LaneEntry& entry) { return entry.address == at->address; });
}

/// The owners of @p entries, each once.
std::vector<project::OwnerKey> owners_of(const std::vector<LaneEntry>& entries) {
	std::vector<project::OwnerKey> owners;
	for (const LaneEntry& entry : entries) {
		const project::OwnerKey key = project::OwnerKey::of(entry.address);
		if (std::ranges::find(owners, key) == owners.end()) {
			owners.push_back(key);
		}
	}
	return owners;
}

} // namespace

Error RecordedLanes::refusal(Context& ctx) const {
	for (auto at = entries_.begin(); at != entries_.end(); ++at) {
		if (seen_before(entries_, at)) {
			continue;
		}
		const project::DocAutoParam* lane = lane_at(ctx.song, at->address);
		if (lane == nullptr) {
			return Error::UNSPECIFIED;
		}
		const bool takes = direction_ == LaneDirection::Undo ? project::undoable(*lane, at->record)
		                                                     : project::redoable(*lane, at->record);
		if (!takes) {
			return Error::UNSPECIFIED;
		}
	}
	return Error::NONE;
}

bool RecordedLanes::run(Context& ctx) {
	const std::vector<project::OwnerKey> owners = owners_of(entries_);
	for (const project::OwnerKey& owner : owners) {
		end_takes(ctx.song, owner);
	}
	bool whole = true;
	for (const LaneEntry& entry : entries_) {
		project::DocAutoParam* lane = lane_at(ctx.song, entry.address);
		if (lane == nullptr) {
			whole = false;
			break;
		}
		const bool took =
		    direction_ == LaneDirection::Undo ? project::undo(*lane, entry.record) : project::redo(*lane, entry.record);
		if (!took) {
			whole = false;
			break;
		}
	}
	for (const project::OwnerKey& owner : owners) {
		mark_lanes_changed(ctx.song, owner);
	}
	std::ranges::reverse(entries_);
	direction_ = direction_ == LaneDirection::Undo ? LaneDirection::Redo : LaneDirection::Undo;
	return whole;
}

std::expected<Inverse, Error> LaneRecords::apply(Context& ctx) {
	if (!lanes_.run(ctx)) {
		return std::unexpected(Error::BUG);
	}
	return make_inverse<LaneRecords>(std::move(lanes_));
}

void RecordedLanes::absorb_newer(RecordedLanes&& newer) {
	newer.entries_.insert(newer.entries_.end(), std::make_move_iterator(entries_.begin()),
	                      std::make_move_iterator(entries_.end()));
	entries_ = std::move(newer.entries_);
}

void RecordedLanes::keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
                                const project::DocBaselines& after) {
	for (LaneEntry& entry : entries_) {
		if (project::OwnerKey::of(entry.address) != set) {
			continue;
		}
		// The set kept its values while the baseline moved: each offset the record gives back moves against it
		const int64_t moved = int64_t{project::baseline_in(after, entry.address.space, entry.address.id)}
		                      - project::baseline_in(before, entry.address.space, entry.address.id);
		project::keep_values(entry.record, -moved);
	}
}

uint64_t lane_scope(const project::ParamAddress& address) noexcept {
	uint64_t scope = (uint64_t{std::to_underlying(address.owner.kind)} << 56)
	                 ^ (uint64_t{std::to_underlying(address.space)} << 48) ^ (uint64_t{address.owner.id} << 24)
	                 ^ (uint64_t{static_cast<uint32_t>(address.owner.row)} << 8) ^ address.id.value;
	if (address.clip_id) {
		scope ^= (uint64_t{*address.clip_id} << 32) | 1;
	}
	return scope;
}

std::size_t RecordedLanes::held_bytes() const noexcept {
	std::size_t bytes = entries_.capacity() * sizeof(LaneEntry);
	for (const LaneEntry& entry : entries_) {
		bytes += project::record_bytes(entry.record);
	}
	return bytes;
}

std::optional<RecordedLanes> trim_lanes(Context& ctx, std::span<const LaneOwnerSpan> owners, uint32_t length) {
	const auto end = static_cast<int32_t>(length);
	std::vector<LaneEntry> entries =
	    record_lanes(ctx, owners,
	                 [&](const LaneOwnerSpan& owner, const project::ParamAddress& address,
	                     project::DocAutoParam& lane) -> std::optional<project::LaneRecord> {
		                 const auto& nodes = lane.nodes();
		                 if (nodes.empty() || nodes[nodes.size() - 1].pos < end) {
			                 return std::nullopt; // nothing past the end: what plays is not read
		                 }
		                 const LanePlay play = lane_play(ctx.song, address);
		                 return project::trim_recorded(play.frame, lane, end, owner.length, play.playing);
	                 });
	if (entries.empty()) {
		return std::nullopt;
	}
	return RecordedLanes{std::move(entries), LaneDirection::Undo};
}

std::optional<project::LaneRecord> clear_lane(Context& ctx, const project::ParamAddress& address,
                                              project::DocAutoParam& lane) {
	// An expression set's clear leaves each dimension at 0 (ExpressionParamSet::deleteAllAutomation)
	const std::optional<int32_t> value_after =
	    address.space == project::ParamSpace::EXPRESSION ? std::optional{0} : std::nullopt;
	if (const std::optional<bridge::LaneTarget> target = lane_target(ctx.song, address)) {
		return automation::delete_automation_recorded(*target, /*shouldNotify=*/false, value_after);
	}
	return project::clear_recorded(lane, lane.clip_offset); // no set plays it: nothing to tell
}

} // namespace deluge::edits
