#pragma once
/// @file
/// @brief The gold knobs' encoders, as a turn onto a centred param's middle holds them there.

#include <cstdint>

namespace deluge::ui::scenes::bind {

/// @brief The board's gold-knob encoders: a knob turned onto a param's middle is held there, so the next turn spends
///        its first physical edge leaving it (main #5391's `ContinuousEncoder::holdAtCenter`). The host's encoders
///        accelerate a turn before the scenes see it, so the hold lives with them.
class KnobHolds {
public:
	virtual ~KnobHolds() = default;
	/// @brief Hold knob @p knob at the centre it was turned onto, and start its speed again.
	/// @param knob 0 for the lower knob, 1 for the upper.
	virtual void hold_at_centre(int32_t knob) = 0;
	/// @brief Let both knobs go from any centre they are held at: the knobs point somewhere else now.
	virtual void release_centres() = 0;
};

} // namespace deluge::ui::scenes::bind
