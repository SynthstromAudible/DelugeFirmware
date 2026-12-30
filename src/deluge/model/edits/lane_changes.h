#pragma once

/// @file
/// @brief The changes an edit makes to lanes: each lane noted for the step's frame before it is written, so the step's
///        lane record holds what it was and is.

#include "model/edits/edit.h"
#include "model/edits/owner_lanes.h"
#include "project/param_address.h"
#include "project/param_edit.h"

import std.compat;

namespace deluge::edits {

/// @brief Trims each lane of @p owners to @p length (a lane that would keep fewer than two nodes cleared, keeping what
///        plays as its clip value), each noted first for the step's frame.
/// @return Whether any lane changed.
[[nodiscard]] bool trim_lanes(Context& ctx, std::span<const LaneOwnerSpan> owners, uint32_t length);

/// @brief Repeats each lane of @p owners from its owner's length to @p length_of(owner), pingponged where
///        @p pingpong_of(owner) says, each noted first for the step's frame.
/// @return Whether any lane changed.
template <class LengthOf, class PingpongOf>
[[nodiscard]] bool repeat_lanes(Context& ctx, std::span<const LaneOwnerSpan> owners, LengthOf&& length_of,
                                PingpongOf&& pingpong_of);

/// @brief Clears each lane of @p owners that holds nodes and @p covers(address) takes, as the engine's set-wide clear
///        does (its players told; an expression lane left at 0, an arp lane keeping the value it showed), each noted
///        first for the step's frame.
/// @return Whether any lane changed.
template <class Covers>
[[nodiscard]] bool clear_lanes(Context& ctx, std::span<const LaneOwnerSpan> owners, Covers&& covers);

/// @brief The clear of one lane, as clear_lanes() clears each, noted first for the step's frame.
/// @return Whether the lane changed.
[[nodiscard]] bool clear_lane(Context& ctx, const project::ParamAddress& address, project::DocAutoParam& lane);

/// @brief Tells the open step's transaction that @p lane, at @p address, is about to be written: a kernel that reaches
/// a
///        lane by walking its owner (for_each_lane) rather than resolving it calls this before its first write. With
///        no transaction open, an unrecorded write clears the history.
void note_lane(Context& ctx, const project::ParamAddress& address, const project::DocAutoParam& lane);

/// @brief Runs @p kernel over every lane of @p owners, the engine's takes ended before and its sets marked changed
///        after.
/// @param kernel Called as kernel(owner, address, lane); notes the lane (note_lane) before writing it and returns
///        whether it changed.
/// @return Whether any lane changed.
template <class Kernel>
[[nodiscard]] bool change_lanes(Context& ctx, std::span<const LaneOwnerSpan> owners, Kernel&& kernel) {
	bool changed = false;
	for (const LaneOwnerSpan& owner : owners) {
		end_takes(ctx.song, owner.key);
		for_each_lane(ctx.song, owner.key, [&](const project::ParamAddress& address, project::DocAutoParam& lane) {
			changed = kernel(owner, address, lane) || changed;
		});
		mark_lanes_changed(ctx.song, owner.key);
	}
	return changed;
}

/// @brief A merge scope for the lane @p address names: every field of the address hashed into 64 bits (an address is
///        wider), so two lanes share one only by chance; an edit scoped by it that must never join two lanes checks
///        same_target() as well.
[[nodiscard]] uint64_t lane_scope(const project::ParamAddress& address) noexcept;

template <class Covers>
bool clear_lanes(Context& ctx, std::span<const LaneOwnerSpan> owners, Covers&& covers) {
	return change_lanes(
	    ctx, owners,
	    [&](const LaneOwnerSpan& /*owner*/, const project::ParamAddress& address, project::DocAutoParam& lane) {
		    return !lane.nodes().empty() && covers(address) && clear_lane(ctx, address, lane);
	    });
}

template <class LengthOf, class PingpongOf>
bool repeat_lanes(Context& ctx, std::span<const LaneOwnerSpan> owners, LengthOf&& length_of, PingpongOf&& pingpong_of) {
	return change_lanes(
	    ctx, owners,
	    [&](const LaneOwnerSpan& owner, const project::ParamAddress& address, project::DocAutoParam& lane) {
		    const auto length = static_cast<uint32_t>(length_of(owner));
		    if (length <= static_cast<uint32_t>(owner.length)) {
			    return false;
		    }
		    note_lane(ctx, address, lane);
		    return project::repeats_changed(lane, static_cast<uint32_t>(owner.length), length, pingpong_of(owner));
	    });
}

} // namespace deluge::edits
