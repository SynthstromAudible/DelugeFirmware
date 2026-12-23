#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"
#include "project/param_address.h"
#include "project/param_automation.h"

import std.compat;

namespace deluge::edits {

/// @brief Shifts a clip's contents (notes and MPE, automation, as asked) by some ticks, wrapping at its length: an
///        instrument clip's rows or an audio clip's sample.
class ShiftClip final : public ReversibleEdit {
public:
	/// @param clip                The clip.
	/// @param shiftAmount         The ticks to shift by (signed).
	/// @param shiftAutomation     Whether its automation shifts too.
	/// @param shiftSequenceAndMPE Whether its notes and MPE shift.
	ShiftClip(project::ClipAddress clip, int32_t shiftAmount, bool shiftAutomation, bool shiftSequenceAndMPE)
	    : clip_(clip), shiftAmount_(shiftAmount), shiftAutomation_(shiftAutomation),
	      shiftSequenceAndMPE_(shiftSequenceAndMPE) {}
	/// @param shifts_lanes Whether it shifts the lanes: the gesture's does; its way back and that one's redo do not,
	/// the
	///                     step's lane record holding the lanes.
	ShiftClip(project::ClipAddress clip, int32_t shiftAmount, bool shiftAutomation, bool shiftSequenceAndMPE,
	          bool shifts_lanes)
	    : clip_(clip), shiftAmount_(shiftAmount), shiftAutomation_(shiftAutomation),
	      shiftSequenceAndMPE_(shiftSequenceAndMPE), shifts_lanes_(shifts_lanes) {}

	/// @return The way back: ShiftClip of the same clip's notes by the opposite amount; Error::BUG for a clip that is
	///         gone, Error::UNSPECIFIED when nothing moved (shifted() false).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its lanes are held by the step's lane record; its inverse shifts the rest back (an audio clip's sample too).
	[[nodiscard]] bool keeps_lanes() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return CLIP_SHIFT: a run of one clip's shifts is one inverse.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::CLIP_SHIFT; }
	/// @return The clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override { return clip_.clip_id; }
	/// @brief Adds the newer shift's amount: one inverse undoes the run's notes. A run back where it began keeps its
	///        step.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;
	/// @return Whether anything moved.
	/// @pre Valid only after apply().
	[[nodiscard]] bool shifted() const { return shifted_; }

private:
	project::ClipAddress clip_;
	int32_t shiftAmount_;
	bool shiftAutomation_;
	bool shiftSequenceAndMPE_;
	bool shifts_lanes_ = true;
	bool shifted_ = false;
};

/// @brief Shifts @p lane of @p owner by @p amount where a shift moves it (an MPE lane with the notes,
///        @p shift_sequence_and_mpe; any other as @p shift_automation asks), noted first for the step's frame.
/// @return Whether it changed.
[[nodiscard]] bool shift_lane_changed(Context& ctx, const LaneOwnerSpan& owner, const project::ParamAddress& address,
                                      project::DocAutoParam& lane, int32_t amount, bool shift_automation,
                                      bool shift_sequence_and_mpe);

} // namespace deluge::edits
