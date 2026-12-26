#pragma once

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Doubles an instrument clip's length, its notes and automation repeated into the new half: the step's row
///        pairs hold the rows (their notes, own lengths and directions), its lane record the lanes.
class MultiplyClip final : public ReversibleEdit {
public:
	/// @param clip The clip.
	explicit MultiplyClip(project::ClipAddress clip) : clip_(clip) {}
	/// @return ClipLengthAndDirection of the clip's length and play direction before; Error::BUG for a clip that is
	///         gone or not an instrument clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its rows and lanes are held by the step's records, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return True: a length change it makes back meets the lanes as the step's lane record leaves them (a shortening
	///         then finds nothing past the end to trim).
	[[nodiscard]] bool follows_lane_record() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipAddress clip_;
};

/// @brief What a multiply changes that no record holds: the clip's length and its own play direction. Undo puts them
///        back after the step's row pairs and lane record put back the rows and lanes, so a shortening finds nothing
///        past the end to trim. Its inverse is itself, with the values it replaced.
class ClipLengthAndDirection final : public ReversibleEdit {
public:
	/// @param clip      The clip.
	/// @param length    Its length.
	/// @param direction Its play direction.
	ClipLengthAndDirection(project::ClipAddress clip, uint32_t length, SequenceDirection direction)
	    : clip_(clip), length_(length), direction_(direction) {}

	/// @return ClipLengthAndDirection of the values before; Error::BUG for a clip that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return True: a length change it makes back meets the lanes as the step's lane record leaves them.
	[[nodiscard]] bool follows_lane_record() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipAddress clip_;
	uint32_t length_;
	SequenceDirection direction_;
};

} // namespace deluge::edits
