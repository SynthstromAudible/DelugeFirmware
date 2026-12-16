#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include <cstddef>
#include <cstdint>
#include <expected>

namespace deluge::edits {

/// @brief Puts the song's tempo back to a samples-per-tick value it held: the inverse of SetTempo, and of itself.
///
/// Leaving a tempo of 1000 BPM or more for one below resets the play position (unless an arrangement is recording),
/// as the legacy tempo record does on undo and redo.
class RestoreTempo final : public ReversibleEdit {
public:
	/// @param time_per_big The samples per timer tick to restore, in 32.32 fixed point.
	explicit RestoreTempo(uint64_t time_per_big) : time_per_big_(time_per_big) {}

	/// @return A RestoreTempo of the tempo replaced.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	uint64_t time_per_big_; ///< Samples per timer tick, 32.32 fixed point.
};

} // namespace deluge::edits
