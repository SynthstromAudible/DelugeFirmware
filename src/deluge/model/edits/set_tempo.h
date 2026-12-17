#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include <cstddef>
#include <expected>

namespace deluge::edits {

/// @brief Sets the song tempo from a samples-per-tick value (the structural TEMPO_CHANGE change).
///
/// Its inverse is a RestoreTempo of the tempo it replaced. Song-global, so no address. The caller owns the grab
/// guard, the tick-time computation, the step and the display. The ordinary tempo-knob value edit goes through
/// SetParamValue on UNPATCHED_TEMPO.
class SetTempo final : public ReversibleEdit {
public:
	/// @param time_per_tick The samples per timer tick to set.
	explicit SetTempo(double time_per_tick) : time_per_tick_(time_per_tick) {}

	/// @return A RestoreTempo of the tempo replaced.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	double time_per_tick_;
};

} // namespace deluge::edits
