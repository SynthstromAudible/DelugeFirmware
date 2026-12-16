#pragma once

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note_vector.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

namespace deluge::edits {

/// @brief Doubles an instrument clip's length, its notes and automation repeated into the new half (the lanes
///        recorded).
class MultiplyClip final : public ReversibleEdit {
public:
	/// @param clip The clip.
	explicit MultiplyClip(project::ClipAddress clip) : clip_(clip) {}
	/// @brief The redo of an undone multiply: its lanes' repeats replayed as recorded.
	MultiplyClip(project::ClipAddress clip, RecordedLanes&& lanes) : clip_(clip), lanes_(std::move(lanes)) {}
	/// @return UnmultiplyClip of the clip's rows' notes and directions before, and the lanes' way back; Error::BUG
	///         for a clip that is gone or not an instrument clip, or a lane its replay cannot take.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Error::UNSPECIFIED where a lane it replays has changed since; else Error::NONE.
	[[nodiscard]] Error refusal(Context& ctx) const override { return lanes_ ? lanes_->refusal(ctx) : Error::NONE; }
	/// @return Whether it replays lanes.
	[[nodiscard]] bool may_refuse() const noexcept override { return lanes_ && !lanes_->empty(); }
	/// @brief Its lanes' offsets moved with a preset save's baselines.
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override {
		if (lanes_) {
			lanes_->keep_values(set, before, after);
		}
	}
	/// @return Its own bytes and its lanes' records.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + (lanes_ ? lanes_->held_bytes() : 0);
	}

private:
	project::ClipAddress clip_;
	std::optional<RecordedLanes> lanes_;
};

/// @brief Undoes a MultiplyClip: the lanes' repeats taken back, each row's notes as they were, the clip and its rows of
///        their own length halved, and the play directions the multiply flattened put back. Its inverse doubles the
///        clip again, its lanes replayed.
class UnmultiplyClip final : public ReversibleEdit {
public:
	/// @brief One row's notes and play direction before the multiply.
	struct RowNotes {
		project::NoteRowId row;      ///< The row.
		NoteVector notes;            ///< Its notes.
		SequenceDirection direction; ///< Its own play direction.
	};

	/// @param clip      The clip.
	/// @param rows      Its rows' notes before the multiply, taken.
	/// @param direction The clip's play direction before.
	/// @param lanes     The lanes' way back, when the multiply repeated any.
	UnmultiplyClip(project::ClipAddress clip, std::vector<RowNotes>&& rows, SequenceDirection direction,
	               std::optional<RecordedLanes>&& lanes)
	    : clip_(clip), rows_(std::move(rows)), direction_(direction), lanes_(std::move(lanes)) {}

	/// @return MultiplyClip of the clip; Error::BUG for a clip that is gone, or a lane its record cannot take.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Error::UNSPECIFIED where a lane it holds has changed since; else Error::NONE.
	[[nodiscard]] Error refusal(Context& ctx) const override { return lanes_ ? lanes_->refusal(ctx) : Error::NONE; }
	/// @return Whether it holds lanes.
	[[nodiscard]] bool may_refuse() const noexcept override { return lanes_ && !lanes_->empty(); }
	/// @brief Its lanes' offsets moved with a preset save's baselines.
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override {
		if (lanes_) {
			lanes_->keep_values(set, before, after);
		}
	}
	/// @return Its own bytes, its notes' and its lanes' records.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;

private:
	project::ClipAddress clip_;
	std::vector<RowNotes> rows_;
	SequenceDirection direction_;
	std::optional<RecordedLanes> lanes_;
};

} // namespace deluge::edits
