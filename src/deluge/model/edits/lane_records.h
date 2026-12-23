#pragma once

/// @file
/// @brief The exact way back of an edit of lanes: each changed lane's record, undone or redone node for node.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "project/lane_records.h"
#include "project/param_address.h"
#include "project/param_edit.h"

import std.compat;

namespace deluge::edits {

/// @brief One changed lane: its address and the record of the change.
struct LaneEntry {
	project::ParamAddress address;
	project::LaneRecord record;
};

/// @brief Which way LaneRecords takes its lanes.
enum class LaneDirection : uint8_t { Undo, Redo };

/// @brief Lanes an edit changed, taken back (or forward again) exactly: each lane given back the version its record
///        holds, refused whole where any lane no longer holds the version the record left it at.
///
/// Entries run in order; a run merged into one record holds the newest edit's entries first on the way back. A value:
/// the edits that change lanes hold one for their way back.
class RecordedLanes {
public:
	RecordedLanes() = default;
	/// @brief Holds @p entries, given in the order they were made, with no spare room: they are held for as long as the
	///        undo step is. Taken back, they run newest first.
	RecordedLanes(std::vector<LaneEntry> entries, LaneDirection direction)
	    : entries_(std::move(entries)), direction_(direction) {
		if (direction_ == LaneDirection::Undo) {
			std::ranges::reverse(entries_);
		}
		entries_.shrink_to_fit();
	}

	/// @return Error::UNSPECIFIED where a lane is gone, or where an entry would meet its lane in a state other than the
	///         one its record left: judged in the order the entries run, each against the lane as the entries before
	///         it (and, in a step's pre-check, the step's newer records) leave it.
	[[nodiscard]] Error refusal(Context& ctx) const;
	/// @brief Takes the lanes this way and becomes the way back: the entries reversed, the direction flipped.
	/// @return False where a lane is gone or refused its record (the lanes before it already taken).
	[[nodiscard]] bool run(Context& ctx);
	/// @brief Takes in a newer record of the same run: its entries go first on the way back.
	void absorb_newer(RecordedLanes&& newer);
	/// @brief A preset save kept @p set's values while its baselines moved from @p before to @p after: each offset the
	///        records give back takes the same difference (ReversibleEdit::keep_values()).
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after);
	/// @return The bytes the entries hold beyond the object itself.
	[[nodiscard]] std::size_t held_bytes() const noexcept;
	[[nodiscard]] bool empty() const noexcept { return entries_.empty(); }

private:
	std::vector<LaneEntry> entries_;
	LaneDirection direction_{LaneDirection::Undo};
};

/// @brief An edit's lanes on their own as an inverse (RecordedLanes): for an edit that changes lanes and nothing else.
class LaneRecords final : public ReversibleEdit {
public:
	explicit LaneRecords(RecordedLanes lanes) : lanes_(std::move(lanes)) {}

	/// @return LaneRecords taking the lanes the other way; Error::BUG where a lane is gone (refusal() says so first).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] Error refusal(Context& ctx) const override { return lanes_.refusal(ctx); }
	[[nodiscard]] bool may_refuse() const noexcept override { return !lanes_.empty(); }
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override {
		lanes_.keep_values(set, before, after);
	}
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this) + lanes_.held_bytes(); }

private:
	RecordedLanes lanes_;
};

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

/// @brief Tells the open step's frame that @p lane, at @p address, is about to be written: a kernel that reaches a
///        lane by walking its owner (for_each_lane) rather than resolving it calls this before its first write. With
///        no frame open, an unrecorded write clears the history.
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

/// @brief A merge scope for the lane @p address names: mixed, not packed (an address is wider than 64 bits), so an
///        edit scoped by it tells apart two lanes that share one by same_target().
[[nodiscard]] uint64_t lane_scope(const project::ParamAddress& address) noexcept;

/// @brief Runs @p kernel over every lane of @p owners, the engine's takes ended before and its sets marked changed
///        after, and collects the record of each lane it changed.
/// @param kernel Called as kernel(owner, address, lane); returns the lane's record, or none where nothing changed.
template <class Kernel>
[[nodiscard]] std::vector<LaneEntry> record_lanes(Context& ctx, std::span<const LaneOwnerSpan> owners,
                                                  Kernel&& kernel) {
	std::vector<LaneEntry> entries;
	for (const LaneOwnerSpan& owner : owners) {
		end_takes(ctx.song, owner.key);
		for_each_lane(ctx.song, owner.key, [&](const project::ParamAddress& address, project::DocAutoParam& lane) {
			if (std::optional<project::LaneRecord> record = kernel(owner, address, lane)) {
				entries.push_back({.address = address, .record = std::move(*record)});
			}
		});
		mark_lanes_changed(ctx.song, owner.key);
	}
	return entries;
}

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
