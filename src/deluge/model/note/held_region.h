#pragma once

/// @file
/// @brief The step-edit region the clip screen holds: where a CC played in is written, instead of the whole clip.
///
/// The model declares it; the shell host defines it, as the held region is the clip screen's.

#include <cstdint>
#include <optional>

class TimelineCounter;

namespace deluge::model {

/// @brief A held region: from @ref pos for @ref length.
struct HeldRegion {
	uint32_t pos;
	uint32_t length;
};

/// @return The region the knobs hold on @p counter (a clip, or the take the arrangement records it into); none when
///         they hold none there.
[[nodiscard]] std::optional<HeldRegion> held_region_for(const TimelineCounter& counter);

} // namespace deluge::model
