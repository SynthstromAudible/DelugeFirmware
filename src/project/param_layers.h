#pragma once

// The arithmetic of param value layers: value = clamp(baseline + clipOffset + nodeOffset). Offsets are unclamped and
// saturate, never wrap; the resolved value clamps to the param's range.

#include "serialization/firmware_version.h"
#include "serialization/value.h"

#include <cstdint>
#include <limits>

namespace deluge::project {

/// @brief The values a param can take.
struct ParamRange {
	int32_t min;
	int32_t max;
};

/// @brief Every param's range but a patch cable's depth.
inline constexpr ParamRange kFullRange{.min = std::numeric_limits<int32_t>::min(),
                                       .max = std::numeric_limits<int32_t>::max()};
/// @brief A patch cable's depth: [-2^30, 2^30], what its knob reaches at either end.
inline constexpr ParamRange kCableDepthRange{.min = -(1 << 30), .max = 1 << 30};

/// @brief @p a + @p b, held at the int64 limits instead of wrapping.
[[nodiscard]] constexpr int64_t add_saturating(int64_t a, int64_t b) {
	int64_t sum = 0;
	if (__builtin_add_overflow(a, b, &sum)) {
		return b > 0 ? std::numeric_limits<int64_t>::max() : std::numeric_limits<int64_t>::min();
	}
	return sum;
}

/// @brief @p value held within @p range.
[[nodiscard]] constexpr int32_t clamp_to(ParamRange range, int64_t value) {
	if (value < range.min) {
		return range.min;
	}
	if (value > range.max) {
		return range.max;
	}
	return static_cast<int32_t>(value);
}

/// @brief The largest magnitude a file's value may have: larger is rejected on load (upstream #5425's limit).
inline constexpr int64_t kMaxLoadedMagnitude = int64_t{1} << 52;

/// @brief Whether a file's @p value is within the magnitude a load accepts.
[[nodiscard]] constexpr bool loadable(int64_t value) {
	return value <= kMaxLoadedMagnitude && value >= -kMaxLoadedMagnitude;
}

/// @brief What a kernel needs to turn a lane's offsets into values and back: its owner's baseline and its param's
/// range.
struct LaneFrame {
	int32_t baseline{0};
	ParamRange range{kFullRange};
};

/// @brief The baseline of a lane no owner's baselines apply to yet: one being read (a song's baselines are taken from
/// its lanes as read, after the read), or one in a store no song holds.
inline constexpr int32_t kUnownedBaseline = 0;
/// @brief The frame of such a lane: kUnownedBaseline, over every param's full range.
inline constexpr LaneFrame kUnownedFrame{.baseline = kUnownedBaseline, .range = kFullRange};

/// @brief The first firmware #5425 saves for: every XML song naming it as the earliest that reads it is one of
/// #5425's, whose lanes are layered strings and whose tracks hold their baselines (it writes no flag of its own).
inline constexpr FirmwareVersion kUpstreamLayersFirmware =
    FirmwareVersion::community({.major = 1, .minor = 4, .patch = 0});

/// @brief Whether a song saving our layers lets a clip play the routes it lacks at its owner's baselines: from
/// `paramLayers` 2. A song saved before played such a clip without them, so its load pins them.
/// @param stamp The song's `paramLayers` node, or nullptr for a song saving no layers.
/// @return True for a scalar stamp other than 1.
[[nodiscard]] inline bool lacking_routes_follow(const serialization::Value* stamp) {
	return stamp != nullptr && stamp->is_scalar() && stamp->str() != "1";
}

} // namespace deluge::project
