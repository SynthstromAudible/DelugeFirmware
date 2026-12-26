#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Doubles an instrument clip's length, its notes and automation repeated into the new half: the step's row
///        pairs hold the rows (their notes, own lengths and directions), its lane record the lanes, and its clip pair
///        the clip's length and play direction.
class MultiplyClip final : public ReversibleEdit {
public:
	/// @param clip The clip.
	explicit MultiplyClip(project::ClipAddress clip) : clip_(clip) {}
	/// @return No inverse: the step's pairs undo it; Error::BUG for a clip that is gone or not an instrument clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its rows, lanes and clip fields are held by the step's records, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return True: a length change it makes back meets the lanes as the step's lane record leaves them (a shortening
	///         then finds nothing past the end to trim).
	[[nodiscard]] bool follows_lane_record() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipAddress clip_;
};

} // namespace deluge::edits
