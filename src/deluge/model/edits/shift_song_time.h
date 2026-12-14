#pragma once

/// @file
/// @brief The song's own lanes moved with arrangement time inserted or deleted, or cut at a position.

#include "model/edits/reversible_edit.h"

#include <cstdint>

namespace deluge::edits {

/// @brief Inserts time into (@p amount > 0) or deletes it from (@p amount < 0) every lane of the song's own set at a
///        position: an insert moves the nodes from it on later; a delete cuts the time out, each tick either side
///        playing what it did.
class ShiftSongTime final : public ReversibleEdit {
public:
	/// @param from   Where the time goes in or the cut starts, in ticks.
	/// @param amount The ticks inserted (> 0) or deleted (< 0).
	ShiftSongTime(int32_t from, int32_t amount) : from_(from), amount_(amount) {}

	/// @return LaneRecords of the lanes it changed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	int32_t from_;
	int32_t amount_;
};

/// @brief Trims every lane of the song's own set at a position (the arrangement cleared beyond it): a lane that would
///        keep fewer than two nodes is cleared, keeping what plays as its clip value.
class TrimSongLanes final : public ReversibleEdit {
public:
	/// @param end Where the lanes end, in ticks.
	explicit TrimSongLanes(int32_t end) : end_(end) {}

	/// @return LaneRecords of the lanes it changed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	int32_t end_;
};

} // namespace deluge::edits
