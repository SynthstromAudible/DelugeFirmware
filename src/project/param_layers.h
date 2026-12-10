#pragma once

// The arithmetic of param value layers: value = clamp(baseline + clipOffset + nodeOffset). Offsets are unclamped and
// saturate, never wrap; the resolved value clamps to the param's range.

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
/// @brief A patch cable's depth: [-2^30, 2^30 - 1].
inline constexpr ParamRange kCableDepthRange{.min = -(1 << 30), .max = (1 << 30) - 1};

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

/// @brief The baseline a site passes until owners have baselines: 0, under which a lane's clip value is its base. The
/// layers' baselines replace every use with the owner's baseline; none outlives that change.
inline constexpr int32_t kPendingBaseline = 0;
/// @brief The frame a site passes until owners have baselines (kPendingBaseline, every param's full range).
inline constexpr LaneFrame kPendingFrame{.baseline = kPendingBaseline, .range = kFullRange};

} // namespace deluge::project
