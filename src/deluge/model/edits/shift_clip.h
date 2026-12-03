#pragma once

#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"

#include <cstdint>
#include <expected>
#include <optional>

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

	/// @return ShiftClip of the same clip by the opposite amount; Error::BUG for a clip that is gone,
	///         Error::UNSPECIFIED when nothing moved (shifted() false).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return CLIP_SHIFT: a run of one clip's shifts is one inverse.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::CLIP_SHIFT; }
	/// @return The clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override { return clip_.clip_id; }
	/// @brief Adds the newer shift's amount: one inverse undoes the run.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;
	/// @return True: a run back where it began cancels its step.
	[[nodiscard]] bool cancels_on_return() const noexcept override { return true; }
	/// @return Whether the run's shifts sum to none.
	[[nodiscard]] bool run_returned() const noexcept override { return shiftAmount_ == 0; }
	/// @return Whether anything moved.
	/// @pre Valid only after apply().
	[[nodiscard]] bool shifted() const { return shifted_; }

private:
	project::ClipAddress clip_;
	int32_t shiftAmount_;
	bool shiftAutomation_;
	bool shiftSequenceAndMPE_;
	bool shifted_ = false;
};

} // namespace deluge::edits
