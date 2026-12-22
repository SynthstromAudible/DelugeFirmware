#pragma once
/// @file
/// @brief The song's sync-scaling clip as an undo step: the clip whose length scales the input clock.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"

import std.compat;

namespace deluge::edits {

/// @brief Makes the clip numbered @p clip the song's sync-scaling clip (none for no clip), re-deriving the tick
///        magnitudes from its length and re-syncing the internal ticks to the input ticks.
///
/// Its inverse is a SetSyncScaling of the clip it replaced, holding the tick magnitudes as they were: undo gives them
/// back exactly, which re-deriving from the old clip's length does not. A clip that is no longer in the song refuses
/// it, with nothing changed. The transport is no versioned record, so the step holds this inverse.
class SetSyncScaling final : public ReversibleEdit {
public:
	/// The tick magnitudes a sync-scaling clip gave the song.
	struct Magnitudes {
		int32_t inside_world;
		int32_t offset_from_bpm;
	};

	/// @param clip  The clip's durable id; none for no sync-scaling clip.
	/// @param exact The tick magnitudes to set; none to derive them from the clip's length.
	explicit SetSyncScaling(std::optional<uint32_t> clip, std::optional<Magnitudes> exact = std::nullopt)
	    : clip_{clip}, exact_{exact} {}

	/// @return A SetSyncScaling of the clip and magnitudes replaced; Error::UNSPECIFIED when the clip is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::optional<uint32_t> clip_;
	std::optional<Magnitudes> exact_;
};

} // namespace deluge::edits
