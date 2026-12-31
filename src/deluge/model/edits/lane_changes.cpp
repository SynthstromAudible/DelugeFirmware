#include "model/edits/lane_changes.h"
#include "model/edits/write_recorder.h"

#include "model/edits/edit.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/project_bridge/lane_target.h"
#include "modulation/automation/lane_ops.h"
#include "project/baselines.h"
#include "project/param_address.h"
#include "project/param_edit.h"

import std.compat;

namespace deluge::edits {

namespace {

/// @brief splitmix64's finalizer: every input bit moves about half the output bits.
constexpr uint64_t mix(uint64_t x) noexcept {
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
	return x ^ (x >> 31);
}

} // namespace

uint64_t lane_scope(const project::ParamAddress& address) noexcept {
	// Three words that between them hold every field of the address, none overlapping another, chained through mix()
	const uint64_t owner = (uint64_t{std::to_underlying(address.owner.kind)} << 56)
	                       | (uint64_t{std::to_underlying(address.space)} << 48) | uint64_t{address.owner.id};
	const uint64_t param = (uint64_t{static_cast<uint32_t>(address.owner.row)} << 32) | address.id.value;
	const uint64_t clip = address.clip_id ? (uint64_t{1} << 32) | *address.clip_id : 0;
	return mix(mix(mix(owner) ^ param) ^ clip);
}

bool trim_lanes(Context& ctx, std::span<const LaneOwnerSpan> owners, uint32_t length) {
	const auto end = static_cast<int32_t>(length);
	return change_lanes(
	    ctx, owners,
	    [&](const LaneOwnerSpan& owner, const project::ParamAddress& address, project::DocAutoParam& lane) {
		    const auto& nodes = lane.nodes();
		    if (nodes.empty() || nodes[nodes.size() - 1].pos < end) {
			    return false; // nothing past the end: what plays is not read
		    }
		    const LanePlay play = lane_play(ctx.song, address);
		    note_lane(ctx, address, lane);
		    return project::trim_changed(play.frame, lane, end, owner.length, play.playing);
	    });
}

void note_lane(Context& ctx, const project::ParamAddress& address, const project::DocAutoParam& lane) {
	ctx.model.note_lane(address, lane, deluge::edits::recorder());
}

bool clear_lane(Context& ctx, const project::ParamAddress& address, project::DocAutoParam& lane) {
	note_lane(ctx, address, lane);
	// An expression set's clear leaves each dimension at 0 (ExpressionParamSet::deleteAllAutomation)
	const std::optional<int32_t> value_after =
	    address.space == project::ParamSpace::EXPRESSION ? std::optional{0} : std::nullopt;
	if (const std::optional<bridge::LaneTarget> target = lane_target(ctx.song, address)) {
		return automation::delete_automation_changed(*target, /*shouldNotify=*/false, value_after);
	}
	return project::clear_changed(lane, lane.clip_offset); // no set plays it: nothing to tell
}

} // namespace deluge::edits
