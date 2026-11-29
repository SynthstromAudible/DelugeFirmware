#pragma once

#include "model/edits/reversible_edit.h"
#include <cstdint>

namespace deluge::edits {

/// @brief Sets the song-global swing amount.
///
/// Its inverse is a SetSwing of the amount it replaced. Successive swing edits in one open step merge, so the step
/// keeps the first edit's inverse and undo returns to the swing before the knob was first turned. Song-global, so no
/// address. The caller owns the clamp, the changed-guard, the step and the display.
class SetSwing final : public ReversibleEdit {
public:
	/// @param swing The swing amount to set, -49..49.
	explicit SetSwing(int8_t swing) : swing_(swing) {}

	/// @return A SetSwing of the amount replaced.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::SWING; }

private:
	int8_t swing_;
};

} // namespace deluge::edits
